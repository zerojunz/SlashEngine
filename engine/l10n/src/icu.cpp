#include "slash/l10n/icu.hpp"

#include "slash/l10n/locale.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {
namespace {

constexpr int kMaxNestingDepth = 32;
constexpr double kMaxExactInt64Double = 9223372036854774784.0;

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
    if (lang == "pt") {
        if (country == "BR") {
            return {".", ",", "R$", true, 2};
        }
        return {".", ",", " €", false, 2};
    }
    if (lang == "es") {
        if (!country.empty() && country != "ES") {
            if (country == "US" || country == "MX") {
                return {",", ".", "$", true, 2};
            }
            return {".", ",", "$", true, 2};
        }
        return {".", ",", " €", false, 2};
    }
    if (lang == "de" || lang == "it" || lang == "nl") {
        if (country == "CH") {
            return {"'", ".", "CHF ", true, 2};
        }
        return {".", ",", " €", false, 2};
    }
    if (lang == "fr") {
        if (country == "CA") {
            return {" ", ",", " $", false, 2};
        }
        if (country == "CH") {
            return {" ", ".", "CHF ", true, 2};
        }
        return {" ", ",", " €", false, 2};
    }
    if (lang == "ru") {
        return {" ", ",", " ₽", false, 2};
    }
    if (lang == "pl") {
        return {" ", ",", " zł", false, 2};
    }
    if (lang == "uk") {
        return {" ", ",", " ₴", false, 2};
    }
    if (lang == "cs") {
        return {" ", ",", " Kč", false, 2};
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
    std::string dyn_buf;
    std::string_view text;
    if (static_cast<std::size_t>(written) < buf.size()) {
        text = std::string_view(buf.data(), static_cast<std::size_t>(written));
    } else {
        dyn_buf.resize(static_cast<std::size_t>(written) + 1U);
        const int second =
            std::snprintf(dyn_buf.data(), dyn_buf.size(), "%.*f", clamped_dec, abs_val);
        if (second <= 0) {
            return "0";
        }
        const std::size_t len =
            std::min<std::size_t>(static_cast<std::size_t>(second), dyn_buf.size() - 1U);
        text = std::string_view(dyn_buf.data(), len);
    }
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

int days_in_month(int year, int month) noexcept {
    static constexpr std::array<int, 12> kDays{31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 0;
    }
    if (month == 2) {
        const bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
        return leap ? 29 : 28;
    }
    return kDays[static_cast<std::size_t>(month - 1)];
}

std::optional<DateParts> parse_date_parts(std::string_view input) {
    const std::string_view s = trim_ws(input);
    if (s.size() >= 10U && s[4] == '-' && s[7] == '-') {
        int y = 0;
        int m = 0;
        int d = 0;
        const auto r1 = std::from_chars(s.data(), s.data() + 4, y);
        const auto r2 = std::from_chars(s.data() + 5, s.data() + 7, m);
        const auto r3 = std::from_chars(s.data() + 8, s.data() + 10, d);
        if (r1.ec == std::errc{} && r1.ptr == s.data() + 4 && r2.ec == std::errc{} &&
            r2.ptr == s.data() + 7 && r3.ec == std::errc{} && r3.ptr == s.data() + 10 && m >= 1 &&
            m <= 12 && d >= 1 && d <= days_in_month(y, m)) {
            return DateParts{y, m, d};
        }
        return std::nullopt;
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

enum class BraceKind : std::uint8_t {
    Normal,
    PluralPlaceholder,
    SelectPlaceholder,
};

BraceKind classify_placeholder_brace(std::string_view pattern, std::size_t open_pos) noexcept {
    std::size_t p = open_pos + 1U;
    std::size_t c1 = std::string_view::npos;
    while (p < pattern.size() && pattern[p] != '{' && pattern[p] != '}') {
        if (pattern[p] == ',') {
            c1 = p;
            break;
        }
        ++p;
    }
    if (c1 == std::string_view::npos) {
        return BraceKind::Normal;
    }
    p = c1 + 1U;
    const std::size_t type_start = p;
    while (p < pattern.size() && pattern[p] != ',' && pattern[p] != '{' && pattern[p] != '}') {
        ++p;
    }
    const std::string_view type = trim_ws(pattern.substr(type_start, p - type_start));
    if (type == "plural" || type == "selectordinal") {
        return BraceKind::PluralPlaceholder;
    }
    if (type == "select") {
        return BraceKind::SelectPlaceholder;
    }
    return BraceKind::Normal;
}

Result<std::size_t> find_matching_brace(std::string_view pattern, std::size_t open_pos,
                                        bool allow_hash_quote) {
    struct Frame {
        BraceKind kind = BraceKind::Normal;
        bool hash_quote = false;
    };
    std::vector<Frame> stack;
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
        const bool current_hash_quote = stack.empty() ? allow_hash_quote : stack.back().hash_quote;
        if (c == '\'') {
            if (i + 1U < pattern.size() && pattern[i + 1U] == '\'') {
                ++i;
                continue;
            }
            if (i + 1U < pattern.size() && (pattern[i + 1U] == '{' || pattern[i + 1U] == '}' ||
                                            (current_hash_quote && pattern[i + 1U] == '#'))) {
                in_quote = true;
                continue;
            }
            continue;
        }
        if (c == '{') {
            if (stack.empty()) {
                const BraceKind kind =
                    allow_hash_quote ? BraceKind::Normal : classify_placeholder_brace(pattern, i);
                stack.push_back({kind, allow_hash_quote});
            } else {
                const Frame& parent = stack.back();
                if (parent.kind == BraceKind::PluralPlaceholder) {
                    stack.push_back({BraceKind::Normal, true});
                } else if (parent.kind == BraceKind::SelectPlaceholder) {
                    stack.push_back({BraceKind::Normal, false});
                } else {
                    const BraceKind kind = classify_placeholder_brace(pattern, i);
                    stack.push_back({kind, parent.hash_quote});
                }
            }
        } else if (c == '}') {
            if (!stack.empty()) {
                stack.pop_back();
            }
            if (stack.empty()) {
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

Result<std::pair<double, std::vector<Branch>>>
parse_branches(std::string_view spec, bool allow_offset, bool allow_hash_quote) {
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
        while (pos < spec.size() && spec[pos] != ' ' && spec[pos] != '\t' && spec[pos] != '\r' &&
               spec[pos] != '\n' && spec[pos] != '{') {
            ++pos;
        }
        std::string_view num_str = spec.substr(num_start, pos - num_start);
        if (!num_str.empty() && num_str.front() == '+') {
            num_str.remove_prefix(1U);
        }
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
        auto close = find_matching_brace(spec, pos, allow_hash_quote);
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

std::optional<double> parse_exact_number(std::string_view s) {
    if (s.empty()) {
        return std::nullopt;
    }
    const std::string copy(s);
    char* end = nullptr;
    const double val = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size() || !std::isfinite(val)) {
        return std::nullopt;
    }
    return val;
}

std::string_view safe_ordinal_category(std::string_view locale, double raw_n) noexcept {
    if (!std::isfinite(raw_n)) {
        return "other";
    }
    const double rounded = std::round(raw_n);
    if (std::abs(rounded) <= kMaxExactInt64Double) {
        return cldr_ordinal_category(locale, static_cast<std::int64_t>(rounded));
    }
    const auto mod100 = static_cast<std::int64_t>(std::fmod(std::abs(rounded), 100.0));
    return cldr_ordinal_category(locale, 100 + mod100);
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
        if (!detail.empty() && detail != "integer" && detail != "percent" && detail != "currency" &&
            detail != "decimal") {
            return make_error(ErrorCode::InvalidArgument,
                              "unsupported ICU number style: " + std::string(detail));
        }
        const double val = arg != nullptr ? arg->as_number() : 0.0;
        return format_number(locale, val, detail);
    }
    if (type == "date") {
        const std::string raw = arg != nullptr ? arg->as_string() : std::string();
        return format_date(locale, raw, detail.empty() ? std::string_view("medium") : detail);
    }
    if (type == "select") {
        auto parsed = parse_branches(detail, false, false);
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
        auto parsed = parse_branches(detail, !is_ordinal, true);
        if (!parsed) {
            return parsed.error();
        }
        const double offset = parsed.value().first;
        const double raw_n = arg != nullptr ? arg->as_number() : 0.0;
        const double adj_n = raw_n - offset;

        const Branch* exact = nullptr;
        const Branch* cat_match = nullptr;
        const Branch* other = nullptr;
        const std::string_view category = is_ordinal ? safe_ordinal_category(locale, raw_n)
                                                     : cldr_cardinal_category(locale, adj_n);

        for (const Branch& b : parsed.value().second) {
            if (!b.selector.empty() && b.selector.front() == '=') {
                const auto parsed_exact =
                    parse_exact_number(std::string_view(b.selector).substr(1U));
                if (parsed_exact && std::isfinite(raw_n) &&
                    std::abs(raw_n - *parsed_exact) < 1e-9) {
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
        const Branch* chosen = other;
        if (exact != nullptr) {
            chosen = exact;
        } else if (cat_match != nullptr) {
            chosen = cat_match;
        }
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
            auto close = find_matching_brace(pattern, i, false);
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
        if (n <= 0) {
            return "0";
        }
        const std::size_t len = std::min<std::size_t>(static_cast<std::size_t>(n), buf.size() - 1U);
        return {buf.data(), len};
    }
    return {};
}

std::string_view cldr_cardinal_category(std::string_view locale, double n) noexcept {
    if (!std::isfinite(n)) {
        return "other";
    }
    const double abs_n = std::abs(n);
    const double rounded = std::round(abs_n);
    const bool is_int = std::abs(abs_n - rounded) < 1e-9;
    const bool in_i64 = rounded <= kMaxExactInt64Double;
    const std::int64_t i = in_i64 ? static_cast<std::int64_t>(rounded) : -1;
    const std::int64_t m100 =
        in_i64 ? (i % 100) : static_cast<std::int64_t>(std::fmod(rounded, 100.0));
    const std::int64_t m10 = m100 % 10;
    const std::string lang = language_code(locale);

    if (lang == "ja" || lang == "zh" || lang == "ko" || lang == "vi" || lang == "th" ||
        lang == "id" || lang == "ms") {
        return "other";
    }
    if (lang == "fr" || lang == "pt") {
        return is_int && in_i64 && (i == 0 || i == 1) ? "one" : "other";
    }
    if (lang == "ru" || lang == "uk" || lang == "sr" || lang == "hr" || lang == "bs") {
        if (!is_int) {
            return "other";
        }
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
        if (in_i64 && i == 1) {
            return "one";
        }
        if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) {
            return "few";
        }
        return "many";
    }
    if (lang == "ar") {
        if (!is_int) {
            return "other";
        }
        if (in_i64 && i == 0) {
            return "zero";
        }
        if (in_i64 && i == 1) {
            return "one";
        }
        if (in_i64 && i == 2) {
            return "two";
        }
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
        if (in_i64 && i == 1) {
            return "one";
        }
        if (in_i64 && i >= 2 && i <= 4) {
            return "few";
        }
        return "other";
    }
    return is_int && in_i64 && i == 1 ? "one" : "other";
}

std::string_view cldr_ordinal_category(std::string_view locale, std::int64_t n) noexcept {
    const std::uint64_t abs_n =
        n < 0 ? (0ULL - static_cast<std::uint64_t>(n)) : static_cast<std::uint64_t>(n);
    const std::string lang = language_code(locale);
    if (lang == "en") {
        const std::uint64_t m10 = abs_n % 10ULL;
        const std::uint64_t m100 = abs_n % 100ULL;
        if (m10 == 1ULL && m100 != 11ULL) {
            return "one";
        }
        if (m10 == 2ULL && m100 != 12ULL) {
            return "two";
        }
        if (m10 == 3ULL && m100 != 13ULL) {
            return "few";
        }
        return "other";
    }
    if (lang == "fr" || lang == "it") {
        return abs_n == 1ULL ? "one" : "other";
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

    static constexpr std::array<const char*, 12> kEnShort{"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    static constexpr std::array<const char*, 12> kEnLong{
        "January", "February", "March",     "April",   "May",      "June",
        "July",    "August",   "September", "October", "November", "December"};
    static constexpr std::array<const char*, 12> kFrShort{"janv.", "févr.", "mars",  "avr.",
                                                          "mai",   "juin",  "juil.", "août",
                                                          "sept.", "oct.",  "nov.",  "déc."};
    static constexpr std::array<const char*, 12> kFrLong{
        "janvier", "février", "mars",      "avril",   "mai",      "juin",
        "juillet", "août",    "septembre", "octobre", "novembre", "décembre"};
    static constexpr std::array<const char*, 12> kDeShort{"Jan.", "Feb.", "März", "Apr.",
                                                          "Mai",  "Juni", "Juli", "Aug.",
                                                          "Sep.", "Okt.", "Nov.", "Dez."};
    static constexpr std::array<const char*, 12> kDeLong{
        "Januar", "Februar", "März",      "April",   "Mai",      "Juni",
        "Juli",   "August",  "September", "Oktober", "November", "Dezember"};

    std::array<char, 64> buf{};
    const auto month_idx = static_cast<std::size_t>(d.month - 1);
    if (lang == "ko") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%04d.%02d.%02d.", d.year, d.month, d.day);
        } else if (st == "long") {
            std::snprintf(buf.data(), buf.size(), "%04d년 %d월 %d일", d.year, d.month, d.day);
        } else {
            std::snprintf(buf.data(), buf.size(), "%04d. %d. %d.", d.year, d.month, d.day);
        }
        return buf.data();
    }
    if (lang == "ja" || lang == "zh") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%04d/%02d/%02d", d.year, d.month, d.day);
        } else if (st == "long") {
            std::snprintf(buf.data(), buf.size(), "%04d年%02d月%02d日", d.year, d.month, d.day);
        } else {
            std::snprintf(buf.data(), buf.size(), "%04d年%d月%d日", d.year, d.month, d.day);
        }
        return buf.data();
    }
    if (lang == "fr") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%02d/%02d/%04d", d.day, d.month, d.year);
        } else {
            const auto& months = st == "long" ? kFrLong : kFrShort;
            std::snprintf(buf.data(), buf.size(), "%d %s %04d", d.day, months[month_idx], d.year);
        }
        return buf.data();
    }
    if (lang == "de") {
        if (st == "short") {
            std::snprintf(buf.data(), buf.size(), "%02d.%02d.%04d", d.day, d.month, d.year);
        } else {
            const auto& months = st == "long" ? kDeLong : kDeShort;
            std::snprintf(buf.data(), buf.size(), "%d. %s %04d", d.day, months[month_idx], d.year);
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
    std::snprintf(buf.data(), buf.size(), "%s %d, %04d", months[month_idx], d.day, d.year);
    return buf.data();
}

Result<std::string> format_icu_message(std::string_view pattern, const FormatArgs& args,
                                       std::string_view locale) {
    return eval_pattern(pattern, args, locale, std::nullopt, 0);
}

}
