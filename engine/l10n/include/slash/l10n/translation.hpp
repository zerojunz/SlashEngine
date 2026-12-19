// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/core/expression.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {

class PluralRules {
public:
    [[nodiscard]] static Result<PluralRules> parse(std::string_view rules);

    [[nodiscard]] int nplurals() const { return nplurals_; }
    [[nodiscard]] const std::string& plural() const { return plural_; }
    [[nodiscard]] int evaluate(int n) const;

    struct Test {
        Expression expression;
        std::shared_ptr<const Test> left;
        std::shared_ptr<const Test> right;
    };

private:
    int nplurals_ = 1;
    std::string plural_;
    std::shared_ptr<const Test> tests_;
};

class Translation {
public:
    [[nodiscard]] const std::string& locale() const { return locale_; }
    void set_locale(std::string_view locale);
    [[nodiscard]] const std::string& plural_rules_override() const { return plural_override_; }
    void set_plural_rules_override(std::string_view rules);
    [[nodiscard]] const PluralRules& plural_rules() const;

    void add_message(std::string_view message, std::string_view translated,
                     std::string_view context = {});
    void add_plural_message(std::string_view message, std::vector<std::string> forms,
                            std::string_view context = {});
    [[nodiscard]] const std::string* message(std::string_view message,
                                             std::string_view context = {}) const;
    [[nodiscard]] const std::string* plural_message(std::string_view message, int n,
                                                    std::string_view context = {}) const;

    struct KeyLess {
        using is_transparent = void;
        template <typename A, typename B>
        bool operator()(const A& a, const B& b) const {
            const std::string_view a_context = a.first;
            const std::string_view b_context = b.first;
            if (a_context != b_context) {
                return a_context < b_context;
            }
            return std::string_view(a.second) < std::string_view(b.second);
        }
    };
    using Messages =
        std::map<std::pair<std::string, std::string>, std::vector<std::string>, KeyLess>;
    [[nodiscard]] const Messages& messages() const { return messages_; }

private:
    std::string locale_ = "en";
    std::string plural_override_;
    Messages messages_;
    mutable std::shared_ptr<const PluralRules> rules_;
};

struct TranslationFile {
    std::vector<Translation> translations;
    struct Problem {
        int line = 0;
        std::string message;
    };
    std::vector<Problem> problems;
};

[[nodiscard]] Result<TranslationFile> read_po(std::string_view text);
[[nodiscard]] Result<TranslationFile> read_mo(std::string_view bytes);

struct CsvOptions {
    char delimiter = ',';
    bool unescape_keys = false;
    bool unescape_translations = true;
};
[[nodiscard]] Result<TranslationFile> read_csv(std::string_view text,
                                               const CsvOptions& options = {});

[[nodiscard]] Result<TranslationFile> read_translation_file(std::string_view path,
                                                            std::string_view text);

struct Placeholders {
    std::vector<std::string> conversions;
    std::set<std::string> names;
};
[[nodiscard]] Placeholders placeholders_of(std::string_view text);
[[nodiscard]] std::string placeholder_problem(std::string_view source, std::string_view translated);

[[nodiscard]] std::string po_escape(std::string_view text);
[[nodiscard]] std::string po_string(std::string_view keyword, std::string_view text);
[[nodiscard]] std::string csv_field(std::string_view text, char delimiter = ',');
struct CsvRow {
    std::size_t begin = 0;
    std::size_t end = 0;
    std::vector<std::string> fields;
};
[[nodiscard]] std::vector<CsvRow> csv_rows(std::string_view text, char delimiter = ',');

}
