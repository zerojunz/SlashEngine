#include "slash/l10n/icu.hpp"

#include "slash/l10n/locale.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {
namespace {

constexpr int kMaxNestingDepth = 32;

std::string_view trim_ws(std::string_view s) noexcept {
    while (!s.empty() &&
           (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1U);
    }
    while (!s.empty() &&
           (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1U);
    }
    return s;
}

std::string language_code(std::string_view locale) {
    const Locale parsed = Locale::parse(locale, false);
    return parsed.language.empty() ? std::string("en") : parsed.language;
}

std::string country_code(std::string_view locale) {
    const Locale parsed = Locale::parse(locale, false);
    return parsed.country;
}

struct NumberLocale {
    std::string_view group = ",";
    std::string_view decimal = ".";
    std::string_view currency = "$";
    bool currency_prefix = true;
    int currency_decimals = 2;
};

NumberLocale number_locale_for(std::string_view locale) {
    const std::string lang = language_code(locale);
    const std::string country = country_code(locale);
    if (lang == "de" || lang == "es" || lang == "it" || lang == "nl" || lang == "pt") {
        if (country == "US" || country == "MX") {
            return {",", ".", "$", true, 2};
        }
        return {".", ",", " €", false, 2};
    }
    if (lang == "fr") {
        if (country == "CA") {
            return {" ", ",", " $", false, 2};
        }
        return {" ", ",", " €", false, 2};
    }
    if (lang == "ru" || lang == "pl" || lang == "uk" || lang == "cs") {
        return {" ", ",", " ₽", false, 2};
    }
    if (lang == "ja") {
        return {",", ".", "¥", true, 0};
    }
    if (lang == "ko") {
        return {",", ".", "₩", true, 0};
    }
    if (lang == "zh") {
        return {",", ".", "¥", true, 2};
    }
    if (country == "GB") {
        return {",", ".", "£", true, 2};
    }
    return {",", ".", "$", true, 2};
}

std::string format_grouped_digits(std::string_view digits, std::string_view sep) {
    if (digits.size() <= 3U || sep.empty()) {
        return std::string(digits);
    }
    std::string out;
    const std::size_t rem = digits.size() % 3U;
    std::size_t i = 0;
    if (rem > 0U) {
        out.append(digits.substr(0U, rem));
        i = rem;
    }
    while (i < digits.size()) {
        if (!out.empty()) {
            out.append(sep);
        }
        out.append(digits.substr(i, 3U));
        i += 3U;
    }
    return out;
}

std::string format_fixed(double value, int decimals, const NumberLocale& nl) {
    if (!std::isfinite(value)) {
        return "0";
    }
    const bool negative = value < 0.0;
    const int clamped_dec = std::clamp(decimals, 0, 6);
    const double abs_val = clamped_dec == 0 ? std::round(std::abs(value)) : std::abs(value);
    std::array<char, 64> buf{};
    const int written = std::snprintf(buf.data(), buf.size(), "%.*f", clamped_dec, abs_val);
    if (written <= 0) {
        return "0";
    }
    const std::string_view text(buf.data(), static_cast<std::size_t>(written));
    const std::size_t dot = text.find('.');
    const std::string_view int_part = dot == std::string_view::npos ? text : text.substr(0U, dot);
    const std::string_view frac_part =
        dot == std::string_view::npos ? std::string_view() : text.substr(dot + 1U);

    std::string out;
    if (negative &&
        (int_part != "0" || frac_part.find_first_not_of('0') != std::string_view::npos)) {
        out.push_back('-');
    }
    out.append(format_grouped_digits(int_part, nl.group));
    if (!frac_part.empty()) {
        out.append(nl.decimal);
        out.append(frac_part);
    }
    return out;
}

std::string format_general(double value, const NumberLocale& nl) {
    if (!std::isfinite(value)) {
        return "0";
    }
    const double rounded = std::round(value);
    if (std::abs(value - rounded) < 1e-9 && std::abs(rounded) < 1e15) {
        return format_fixed(rounded, 0, nl);
    }
    std::string s = format_fixed(value, 3, nl);
    const std::size_t dec_pos = s.rfind(nl.decimal);
    if (dec_pos != std::string::npos) {
        while (!s.empty() && s.back() == '0') {
            s.pop_back();
        }
        if (s.size() >= nl.decimal.size() && std::string_view(s).ends_with(nl.decimal)) {
            s.erase(s.size() - nl.decimal.size());
        }
    }
    return s;
}

struct DateParts {
    int year = 1970;
    int month = 1;
    int day = 1;
};

std::optional<DateParts> parse_date_parts(std::string_view input) {
    const std::string_view s = trim_ws(input);
    if (s.size() >= 10U && s[4] == '-' && s[7] == '-') {
        int y = 0;
        int m = 0;
        int d = 0;
        const auto r1 = std::from_chars(s.data(), s.data() + 4, y);
        const auto r2 = std::from_chars(s.data() + 5, s.data() + 7, m);
        const auto r3 = std::from_chars(s.data() + 8, s.data() + 10, d);
        if (r1.ec == std::errc{} && r2.ec == std::errc{} && r3.ec == std::errc{} && m >= 1 &&
            m <= 12 && d >= 1 && d <= 31) {
            return DateParts{y, m, d};
        }
    }
    std::int64_t epoch = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), epoch);
    if (r.ec == std::errc{} && r.ptr == s.data() + s.size()) {
        const auto tt = static_cast<std::time_t>(epoch);
        std::tm utc{};
#if defined(_WIN32)
        if (gmtime_s(&utc, &tt) == 0) {
            return DateParts{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday};
        }
#else
        if (gmtime_r(&tt, &utc) != nullptr) {
            return DateParts{utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday};
        }
#endif
    }
    return std::nullopt;
}

Result<std::size_t> find_matching_brace(std::string_view pattern, std::size_t open_pos) {
    int depth = 0;
    bool in_quote = false;
    for (std::size_t i = open_pos; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (in_quote) {
            if (c == '\'') {
                if (i + 1U < pattern.size() && pattern[i + 1U] == '\'') {
                    ++i;
                } else {
                    in_quote = false;
                }
            }
            continue;
        }
        if (c == '\'') {
            if (i + 1U < pattern.size() && pattern[i + 1U] == '\'') {
                ++i;
                continue;
            }
            if (i + 1U < pattern.size() &&
                (pattern[i + 1U] == '{' || pattern[i + 1U] == '}' || pattern[i + 1U] == '#')) {
                in_quote = true;
                continue;
            }
            continue;
        }
        if (c == '{') {
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0) {
                return i;
            }
        }
    }
    return make_error(ErrorCode::InvalidArgument, "unmatched '{' in ICU message pattern");
}

Result<std::string> eval_pattern(std::string_view pattern, const FormatArgs& args,
                                 std::string_view locale, std::optional<double> plural_number,
                                 int depth);

struct Branch {
    std::string selector;
    std::string_view body;
};

Result<std::pair<double, std::vector<Branch>>> parse_branches(std::string_view spec,
                                                              bool allow_offset) {
    double offset = 0.0;
    std::vector<Branch> branches;
    std::size_t pos = 0;

    auto skip_ws = [&]() {
        while (pos < spec.size() &&
               (spec[pos] == ' ' || spec[pos] == '\t' || spec[pos] == '\r' || spec[pos] == '\n')) {
            ++pos;
        }
    };

    skip_ws();
    if (allow_offset && spec.substr(pos).starts_with("offset:")) {
        pos += 7U;
        skip_ws();
        const std::size_t num_start = pos;
        while (pos < spec.size() && (spec[pos] == '-' || spec[pos] == '+' || spec[pos] == '.' ||
                                     (spec[pos] >= '0' && spec[pos] <= '9'))) {
            ++pos;
        }
        const std::string_view num_str = spec.substr(num_start, pos - num_start);
        if (num_str.empty()) {
            return make_error(ErrorCode::InvalidArgument, "invalid offset in ICU plural pattern");
        }
        int parsed = 0;
        const auto res = std::from_chars(num_str.data(), num_str.data() + num_str.size(), parsed);
        if (res.ec != std::errc{} || res.ptr != num_str.data() + num_str.size()) {
            return make_error(ErrorCode::InvalidArgument, "non-integer offset in ICU plural");
        }
        offset = static_cast<double>(parsed);
        skip_ws();
    }

    while (pos < spec.size()) {
        skip_ws();
        if (pos >= spec.size()) {
            break;
        }
        const std::size_t sel_start = pos;
        while (pos < spec.size() && spec[pos] != '{' && spec[pos] != ' ' && spec[pos] != '\t' &&
               spec[pos] != '\r' && spec[pos] != '\n') {
            ++pos;
        }
        const std::string_view selector = spec.substr(sel_start, pos - sel_start);
        if (selector.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "expected branch selector in ICU pattern");
        }
        skip_ws();
        if (pos >= spec.size() || spec[pos] != '{') {
            return make_error(ErrorCode::InvalidArgument, "expected '{' after ICU branch selector");
        }
        auto close = find_matching_brace(spec, pos);
        if (!close) {
            return close.error();
        }
        branches.push_back(
            {std::string(selector), spec.substr(pos + 1U, close.value() - (pos + 1U))});
        pos = close.value() + 1U;
    }

    if (branches.empty()) {
        return make_error(ErrorCode::InvalidArgument, "ICU select/plural has no branches");
    }
    return std::make_pair(offset, std::move(branches));
}

Result<std::string> eval_placeholder(std::string_view inner, const FormatArgs& args,
                                     std::string_view locale, int depth) {
    const std::size_t c1 = inner.find(',');
    const std::string_view name =
        trim_ws(c1 == std::string_view::npos ? inner : inner.substr(0U, c1));
    if (name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "empty placeholder name in ICU message");
    }
    const auto arg_it = args.find(name);
    const FormatArg* arg = arg_it != args.end() ? &arg_it->second : nullptr;

    if (c1 == std::string_view::npos) {
        if (arg == nullptr) {
            return std::string("{") + std::string(name) + "}";
        }
        if (arg->is_number()) {
            return format_number(locale, arg->as_number(), {});
        }
        return arg->as_string();
    }

    const std::string_view rest = inner.substr(c1 + 1U);
    const std::size_t c2 = rest.find(',');
    const std::string_view type =
        trim_ws(c2 == std::string_view::npos ? rest : rest.substr(0U, c2));
    const std::string_view detail =
        c2 == std::string_view::npos ? std::string_view() : trim_ws(rest.substr(c2 + 1U));

    if (type == "number") {
        const double val = arg != nullptr ? arg->as_number() : 0.0;
        return format_number(locale, val, detail);
    }
    if (type == "date") {
        const std::string raw = arg != nullptr ? arg->as_string() : std::string();
        return format_date(locale, raw, detail.empty() ? std::string_view("medium") : detail);
    }
    if (type == "select") {
        auto parsed = parse_branches(detail, false);
        if (!parsed) {
            return parsed.error();
        }
        const std::string key = arg != nullptr ? arg->as_string() : std::string();
        const Branch* chosen = nullptr;
        const Branch* other = nullptr;
        for (const Branch& b : parsed.value().second) {
            if (b.selector == key) {
                chosen = &b;
                break;
            }
            if (b.selector == "other") {
                other = &b;
            }
        }
        if (chosen == nullptr) {
            chosen = other;
        }
        if (chosen == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "ICU select missing 'other' branch");
        }
        return eval_pattern(chosen->body, args, locale, std::nullopt, depth + 1);
    }
    if (type == "plural" || type == "selectordinal") {
        const bool is_ordinal = type == "selectordinal";
        auto parsed = parse_branches(detail, !is_ordinal);
        if (!parsed) {
            return parsed.error();
        }
        const double offset = parsed.value().first;
        const double raw_n = arg != nullptr ? arg->as_number() : 0.0;
        const double adj_n = raw_n - offset;

        const Branch* exact = nullptr;
        const Branch* cat_match = nullptr;
        const Branch* other = nullptr;
        const std::string_view category =
            is_ordinal
                ? cldr_ordinal_category(locale, static_cast<std::int64_t>(std::llround(raw_n)))
                : cldr_cardinal_category(locale, adj_n);

        for (const Branch& b : parsed.value().second) {
            if (!b.selector.empty() && b.selector.front() == '=') {
                const std::string_view eq_num = std::string_view(b.selector).substr(1U);
                std::int64_t val = 0;
                const auto r = std::from_chars(eq_num.data(), eq_num.data() + eq_num.size(), val);
                if (r.ec == std::errc{} && r.ptr == eq_num.data() + eq_num.size() &&
                    std::abs(raw_n - static_cast<double>(val)) < 1e-9) {
                    exact = &b;
                    break;
                }
            }
            if (b.selector == category && cat_match == nullptr) {
                cat_match = &b;
            }
            if (b.selector == "other") {
                other = &b;
            }
        }
        const Branch* chosen =
            exact != nullptr ? exact : (cat_match != nullptr ? cat_match : other);
        if (chosen == nullptr) {
            return make_error(ErrorCode::InvalidArgument, "ICU plural missing 'other' branch");
        }
        return eval_pattern(chosen->body, args, locale, adj_n, depth + 1);
    }
    return make_error(ErrorCode::InvalidArgument,
                      "unsupported ICU format type: " + std::string(type));
}

Result<std::string> eval_pattern(std::string_view pattern, const FormatArgs& args,
                                 std::string_view locale, std::optional<double> plural_number,
                                 int depth) {
    if (depth > kMaxNestingDepth) {
        return make_error(ErrorCode::InvalidArgument, "ICU message nesting limit exceeded");
    }
    std::string out;
    out.reserve(pattern.size());
    bool in_quote = false;
    std::size_t i = 0;
    while (i < pattern.size()) {
        const char c = pattern[i];
        if (in_quote) {
            if (c == '\'') {
                if (i + 1U < pattern.size() && pattern[i + 1U] == '\'') {
                    out.push_back('\'');
                    i += 2U;
                } else {
                    in_quote = false;
                    ++i;
                }
            } else {
                out.push_back(c);
                ++i;
            }
            continue;
        }
        if (c == '\'') {
            if (i + 1U < pattern.size() && pattern[i + 1U] == '\'') {
                out.push_back('\'');
                i += 2U;
                continue;
            }
            if (i + 1U < pattern.size() &&
                (pattern[i + 1U] == '{' || pattern[i + 1U] == '}' ||
                 (plural_number.has_value() && pattern[i + 1U] == '#'))) {
                in_quote = true;
                ++i;
                continue;
            }
            out.push_back('\'');
            ++i;
            continue;
        }
        if (c == '#' && plural_number.has_value()) {
            out.append(format_number(locale, *plural_number, {}));
            ++i;
            continue;
        }
        if (c == '}') {
            return make_error(ErrorCode::InvalidArgument, "unexpected '}' in ICU message pattern");
        }
        if (c == '{') {
            auto close = find_matching_brace(pattern, i);
            if (!close) {
                return close.error();
            }
            auto piece = eval_placeholder(pattern.substr(i + 1U, close.value() - (i + 1U)), args,
                                          locale, depth);
            if (!piece) {
                return piece.error();
            }
            out.append(piece.value());
            i = close.value() + 1U;
            continue;
        }
        out.push_back(c);
        ++i;
    }
    return out;
}

}

std::string FormatArg::as_string() const {
    if (const auto* s = std::get_if<std::string>(&value)) {
        return *s;
    }
    if (const auto* i = std::get_if<std::int64_t>(&value)) {
        return std::to_string(*i);
    }
    if (const auto* d = std::get_if<double>(&value)) {
        std::array<char, 64> buf{};
        const int n = std::snprintf(buf.data(), buf.size(), "%.12g", *d);
        return n > 0 ? std::string(buf.data(), static_cast<std::size_t>(n)) : std::string("0");
    }
    return {};
}

std::string_view cldr_cardinal_category(std::string_view locale, double n) noexcept {
    const double abs_n = std::abs(n);
    const double rounded = std::round(abs_n);
    const bool is_int = std::abs(abs_n - rounded) < 1e-9;
    const auto i = static_cast<std::int64_t>(rounded);
    const std::string lang = language_code(locale);

    if (lang == "ja" || lang == "zh" || lang == "ko" || lang == "vi" || lang == "th" ||
        lang == "id" || lang == "ms") {
        return "other";
    }
    if (lang == "fr" || lang == "pt") {
        return (i == 0 || i == 1) && is_int ? "one" : "other";
    }
    if (lang == "ru" || lang == "uk" || lang == "sr" || lang == "hr" || lang == "bs") {
        if (!is_int) {
            return "other";
        }
        const std::int64_t m10 = i % 10;
        const std::int64_t m100 = i % 100;
        if (m10 == 1 && m100 != 11) {
            return "one";
        }
        if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) {
            return "few";
        }
        return "many";
    }
    if (lang == "pl") {
        if (!is_int) {
            return "other";
        }
        if (i == 1) {
            return "one";
        }
        const std::int64_t m10 = i % 10;
        const std::int64_t m100 = i % 100;
        if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) {
            return "few";
        }
        return "many";
    }
    if (lang == "ar") {
        if (!is_int) {
            return "other";
        }
        if (i == 0) {
            return "zero";
        }
        if (i == 1) {
            return "one";
        }
        if (i == 2) {
            return "two";
        }
        const std::int64_t m100 = i % 100;
        if (m100 >= 3 && m100 <= 10) {
            return "few";
        }
        if (m100 >= 11 && m100 <= 99) {
            return "many";
        }
        return "other";
    }
    if (lang == "cs" || lang == "sk") {
        if (!is_int) {
            return "many";
        }
        if (i == 1) {
            return "one";
        }
        if (i >= 2 && i <= 4) {
            return "few";
        }
        return "other";
    }
    return is_int && i == 1 ? "one" : "other";
}

std::string_view cldr_ordinal_category(std::string_view locale, std::int64_t n) noexcept {
    const std::int64_t abs_n = n < 0 ? -n : n;
    const std::string lang = language_code(locale);
    if (lang == "en") {
        const std::int64_t m10 = abs_n % 10;
        const std::int64_t m100 = abs_n % 100;
        if (m10 == 1 && m100 != 11) {
            return "one";
        }
        if (m10 == 2 && m100 != 12) {
            return "two";
        }
        if (m10 == 3 && m100 != 13) {
            return "few";
        }
        return "other";
    }
    if (lang == "fr" || lang == "it") {
        return abs_n == 1 ? "one" : "other";
    }
    return "other";
}

std::string format_number(std::string_view locale, double value, std::string_view style) {
    const NumberLocale nl = number_locale_for(locale);
    const std::string_view s = trim_ws(style);
    if (s == "integer") {
        return format_fixed(std::round(value), 0, nl);
    }
    if (s == "percent") {
        return format_fixed(std::round(value * 100.0), 0, nl) + "%";
    }
    if (s == "currency") {
        const bool neg = value < 0.0;
        const std::string digits = format_fixed(std::abs(value), nl.currency_decimals, nl);
        std::string out;
        if (neg) {
            out.push_back('-');
        }
        if (nl.currency_prefix) {
            out.append(nl.currency);
            out.append(digits);
        } else {
            out.append(digits);
            out.append(nl.currency);
        }
        return out;
    }
    return format_general(value, nl);
}

std::string format_date(std::string_view locale, std::string_view iso_or_epoch,
                        std::string_view style) {
    const auto parsed = parse_date_parts(iso_or_epoch);
    if (!parsed) {
        return std::string(iso_or_epoch);
    }
    const DateParts& d = *parsed;
    const std::string lang = language_code(locale);
    const std::string country = country_code(locale);
    const std::string_view st = trim_ws(style);

    static constexpr std::array<std::string_view, 12> kEnShort{
        "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static constexpr std::array<std::string_view, 12> kEnLong{
        "January", "February", "March",     "April",   "May",      "June",
        "July",    "August",   "September", "October", "November", "December"};
    static constexpr std::array<std::string_view, 12> kFrShort{"janv.", "févr.", "mars",  "avr.",
                                                               "mai",   "juin",  "juil.", "août",
                                                               "sept.", "oct.",  "nov.",  "déc."};
    static constexpr std::array<std::string_view, 12> kDeShort{"Jan.", "Feb.", "März", "Apr.",
                                                               "Mai",  "Juni", "Juli", "Aug.",
                                                               "Sep.", "Okt.", "Nov.", "Dez."};

    std::array<char, 64> buf{};
    if (lang == "ja" || lang == "zh" || lang == "ko") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%04d/%02d/%02d", d.year, d.month, d.day);
        } else {
            std::snprintf(buf.data(), buf.size(), "%04d年%d月%d日", d.year, d.month, d.day);
        }
        return buf.data();
    }
    if (lang == "fr") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%02d/%02d/%04d", d.day, d.month, d.year);
        } else {
            std::snprintf(buf.data(), buf.size(), "%d %s %04d", d.day,
                          std::string(kFrShort[static_cast<std::size_t>(d.month - 1)]).c_str(),
                          d.year);
        }
        return buf.data();
    }
    if (lang == "de") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%02d.%02d.%04d", d.day, d.month, d.year);
        } else {
            std::snprintf(buf.data(), buf.size(), "%d. %s %04d", d.day,
                          std::string(kDeShort[static_cast<std::size_t>(d.month - 1)]).c_str(),
                          d.year);
        }
        return buf.data();
    }
    if (st == "short") {
        if (country == "GB" || country == "AU") {
            std::snprintf(buf.data(), buf.size(), "%02d/%02d/%04d", d.day, d.month, d.year);
        } else {
            std::snprintf(buf.data(), buf.size(), "%02d/%02d/%04d", d.month, d.day, d.year);
        }
        return buf.data();
    }
    const auto& months = st == "long" ? kEnLong : kEnShort;
    std::snprintf(buf.data(), buf.size(), "%s %d, %04d",
                  std::string(months[static_cast<std::size_t>(d.month - 1)]).c_str(), d.day,
                  d.year);
    return buf.data();
}

Result<std::string> format_icu_message(std::string_view pattern, const FormatArgs& args,
                                       std::string_view locale) {
    return eval_pattern(pattern, args, locale, std::nullopt, 0);
}

}
