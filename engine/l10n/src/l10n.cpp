// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/l10n/l10n.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/text.hpp"
#include "slash/l10n/locale.hpp"
#include "slash/platform/locale.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::l10n {
namespace {

constexpr std::array<std::string_view, 4> kDirections{"application_locale", "ltr", "rtl",
                                                      "system_locale"};

struct Source {
    std::string path;
    asset::Handle<TranslationFile> file;
    asset::Handle<std::string> text;
    std::uint64_t version = 0;
    std::vector<Translation> translations;
    std::vector<FileProblem> problems;
};

struct State {
    Settings settings;
    std::string locale = "en";
    std::string system = "en";
    mutable std::mutex mutex;
    mutable std::vector<Source> sources;
    std::vector<FileProblem> load_problems;
    mutable std::map<std::string, std::vector<int>, std::less<>> scores;
    struct RevisionWatch {
        std::shared_ptr<const std::atomic<std::uint64_t>> token;
        std::uint64_t last_revision = 0;
    };
    mutable std::vector<RevisionWatch> revision_watches;
    mutable std::uint64_t source_scans = 0;
    mutable std::uint64_t revision = 1;
};

const State* state_of(const world::World& world) {
    const auto* found = world.ecs().ctx().find<std::shared_ptr<State>>();
    return found != nullptr ? found->get() : nullptr;
}

State* state_of(world::World& world) {
    auto* found = world.ecs().ctx().find<std::shared_ptr<State>>();
    return found != nullptr ? found->get() : nullptr;
}

void track_revision_token(State& state, const asset::Assets& assets) {
    auto token = assets.revision_token();
    if (token == nullptr) {
        return;
    }
    const bool already_tracked =
        std::ranges::any_of(state.revision_watches, [&token](const State::RevisionWatch& watch) {
            return watch.token.get() == token.get();
        });
    if (already_tracked) {
        return;
    }
    const std::uint64_t current = token->load(std::memory_order_acquire);
    state.revision_watches.push_back({std::move(token), current});
}

void refresh(const State& state, bool force = false) {
    if (!force && !state.revision_watches.empty()) {
        bool any_changed = false;
        for (State::RevisionWatch& watch : state.revision_watches) {
            if (watch.token == nullptr) {
                continue;
            }
            const std::uint64_t current = watch.token->load(std::memory_order_acquire);
            if (current != watch.last_revision) {
                watch.last_revision = current;
                any_changed = true;
            }
        }
        if (!any_changed) {
            return;
        }
    }
    bool changed = false;
    for (Source& source : state.sources) {
        ++state.source_scans;
        const std::uint64_t version = source.file ? source.file.version() : source.text.version();
        if (version == source.version) {
            continue;
        }
        changed = true;
        source.version = version;
        source.translations.clear();
        source.problems.clear();
        Result<TranslationFile> read =
            source.file ? Result<TranslationFile>(*source.file) : read_csv(*source.text);
        if (!read) {
            source.problems.push_back({source.path, 0, read.error().message});
            continue;
        }
        source.translations = std::move(read.value().translations);
        for (const TranslationFile::Problem& problem : read.value().problems) {
            source.problems.push_back({source.path, problem.line, problem.message});
        }
    }
    if (changed) {
        state.scores.clear();
        ++state.revision;
    }
}

const std::vector<int>& scores_for(const State& state, std::string_view locale) {
    auto found = state.scores.find(locale);
    if (found == state.scores.end()) {
        std::vector<int> scores;
        for (const Source& source : state.sources) {
            for (const Translation& translation : source.translations) {
                scores.push_back(compare_locales(locale, translation.locale()));
            }
        }
        found = state.scores.emplace(std::string(locale), std::move(scores)).first;
    }
    return found->second;
}

template <typename Get>
const std::string* message_from(const State& state, std::string_view locale, const Get& get) {
    const std::vector<int>& scores = scores_for(state, locale);
    const std::string* best = nullptr;
    int best_score = 0;
    std::size_t index = 0;
    for (const Source& source : state.sources) {
        for (const Translation& translation : source.translations) {
            const int score = scores[index++];
            if (score <= 0 || score < best_score) {
                continue;
            }
            const std::string* found = get(translation);
            if (found == nullptr || found->empty()) {
                continue;
            }
            best = found;
            best_score = score;
            if (score == 10) {
                return best;
            }
        }
    }
    return best;
}

template <typename Get>
const std::string* lookup(const State& state, const Get& get) {
    const std::string* found = message_from(state, state.locale, get);
    if (found == nullptr && state.settings.fallback.size() >= 2) {
        found = message_from(state, state.settings.fallback, get);
    }
    return found;
}

constexpr std::array<std::string_view, 52> kAccented{
    "Å", "ß", "Ç", "Ð", "É", "F́", "Ĝ", "Ĥ", "Ĩ", "Ĵ", "ĸ", "Ł", "Ḿ", "й", "Ö", "Ṕ", "Q́", "Ř",
    "Ŝ", "Ŧ", "Ũ", "Ṽ", "Ŵ", "X́", "Ÿ", "Ž", "á", "ḅ", "ć", "d́", "é", "f́", "ǵ", "h̀", "í", "ǰ",
    "ḱ", "ł", "m̀", "ή", "ô", "ṕ", "q́", "ŕ", "š", "ŧ", "ü", "ṽ", "ŵ", "x́", "ý", "ź",
};

bool is_placeholder(const std::u32string& message, std::size_t i) {
    if (i + 1 >= message.size() || message[i] != U'%') {
        return false;
    }
    const char32_t c = message[i + 1];
    return c == U's' || c == U'c' || c == U'd' || c == U'o' || c == U'x' || c == U'X' || c == U'f';
}

bool keep_placeholder(const Pseudolocalization& settings, const std::u32string& message,
                      std::size_t& i, std::u32string& out) {
    if (!settings.skip_placeholders || !is_placeholder(message, i)) {
        return false;
    }
    out += message[i];
    out += message[i + 1];
    ++i;
    return true;
}

std::u32string override_string(const Pseudolocalization& settings, const std::u32string& message) {
    std::u32string out;
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (!keep_placeholder(settings, message, i, out)) {
            out += U'*';
        }
    }
    return out;
}

std::u32string double_vowels(const Pseudolocalization& settings, const std::u32string& message) {
    std::u32string out;
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (keep_placeholder(settings, message, i, out)) {
            continue;
        }
        const char32_t c = message[i];
        out += c;
        if (std::u32string_view(U"aeiouAEIOU").find(c) != std::u32string_view::npos) {
            out += c;
        }
    }
    return out;
}

std::u32string accented(const Pseudolocalization& settings, const std::u32string& message) {
    std::u32string out;
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (keep_placeholder(settings, message, i, out)) {
            continue;
        }
        const char32_t c = message[i];
        if (c >= U'A' && c <= U'Z') {
            out += to_utf32(kAccented[c - U'A']);
        } else if (c >= U'a' && c <= U'z') {
            out += to_utf32(kAccented[26 + (c - U'a')]);
        } else {
            out += c;
        }
    }
    return out;
}

std::u32string fake_bidi(const Pseudolocalization& settings, const std::u32string& message) {
    constexpr char32_t kPrefix = 0x202E;
    constexpr char32_t kSuffix = 0x202C;
    std::u32string out(1, kPrefix);
    for (std::size_t i = 0; i < message.size(); ++i) {
        if (message[i] == U'\n') {
            out += kSuffix;
            out += message[i];
            out += kPrefix;
        } else if (settings.skip_placeholders && is_placeholder(message, i)) {
            out += kSuffix;
            out += message[i];
            out += message[i + 1];
            out += kPrefix;
            ++i;
        } else {
            out += message[i];
        }
    }
    out += kSuffix;
    return out;
}

json::Value boolean(bool value, std::string_view description) {
    json::Value schema;
    schema["type"] = "boolean";
    schema["default"] = value;
    schema["description"] = description;
    return schema;
}

json::Value string(std::string_view value, std::string_view description) {
    json::Value schema;
    schema["type"] = "string";
    schema["default"] = value;
    schema["description"] = description;
    return schema;
}

json::Value object(std::string_view description) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["description"] = description;
    return schema;
}

const json::Value* member(const json::Value* object, std::string_view key) {
    return object != nullptr && object->is_object() ? object->find(key) : nullptr;
}

void read_bool(const json::Value* object, std::string_view key, bool& out) {
    if (const json::Value* value = member(object, key); value != nullptr && value->is_bool()) {
        out = value->as_bool();
    }
}

void read_string(const json::Value* object, std::string_view key, std::string& out) {
    if (const json::Value* value = member(object, key); value != nullptr && value->is_string()) {
        out = value->as_string();
    }
}

bool translation_suffix(std::string_view path) {
    return path.ends_with(".csv") || path.ends_with(".po") || path.ends_with(".mo") ||
           path.ends_with(".xlf") || path.ends_with(".xliff");
}

void load_sources(State& state, asset::Assets& assets) {
    const std::scoped_lock lock(state.mutex);
    state.sources.clear();
    state.scores.clear();
    state.load_problems.clear();
    state.revision_watches.clear();
    for (const std::string& path : state.settings.translations) {
        Source source;
        source.path = path;
        if (path.ends_with(".po") || path.ends_with(".mo") || path.ends_with(".xlf") ||
            path.ends_with(".xliff")) {
            auto loaded = assets.load<TranslationFile>(path);
            if (!loaded) {
                state.load_problems.push_back({path, 0, loaded.error().message});
                continue;
            }
            source.file = std::move(loaded).value();
        } else {
            auto loaded = assets.load<std::string>(path);
            if (!loaded) {
                state.load_problems.push_back({path, 0, loaded.error().message});
                continue;
            }
            source.text = std::move(loaded).value();
        }
        state.sources.push_back(std::move(source));
        track_revision_token(state, assets);
    }
    refresh(state, true);
}

}

json::Value settings_schema() {
    json::Value translations;
    translations["type"] = "array";
    translations["items"]["type"] = "string";
    translations["default"] = json::Array{};
    translations["description"] =
        "Translation files by project path: CSV files (a keys column, then a column per locale) "
        "and gettext .po and .mo files.";
    json::Value schema = object("Translations, the locales the game looks in and how they lay "
                                "out controls.");
    schema["properties"]["translations"] = std::move(translations);
    schema["properties"]["fallback"] =
        string("en", "The locale to look in when the player's has no translation of a message; "
                     "\"\" for none, so the source text shows.");
    schema["properties"]["test"] =
        string("", "A locale to run in instead of the player's, to check a translation; \"\" "
                   "for the player's.");

    json::Value pseudo = object("A fake translation of every message that shows untranslated, "
                                "clipped or right-to-left-unready text.");
    pseudo["properties"]["enabled"] = boolean(false, "Pseudolocalize every message looked up.");
    pseudo["properties"]["replace_with_accents"] =
        boolean(true, "Replace letters with accented ones: \"Start\" is \"Ŝŧáŕŧ\".");
    pseudo["properties"]["double_vowels"] =
        boolean(false, "Write vowels twice, a rough look at longer text.");
    pseudo["properties"]["fake_bidi"] = boolean(false, "Show text as if written right to left.");
    pseudo["properties"]["override"] =
        boolean(false, "Replace every character with '*', so nothing reads as the source.");
    pseudo["properties"]["expansion_ratio"]["type"] = "number";
    pseudo["properties"]["expansion_ratio"]["minimum"] = 0;
    pseudo["properties"]["expansion_ratio"]["maximum"] = 1;
    pseudo["properties"]["expansion_ratio"]["default"] = 0;
    pseudo["properties"]["expansion_ratio"]["description"] =
        "How much longer text gets, as underscores around it: 0.3 adds 30% of its length.";
    pseudo["properties"]["prefix"] = string("[", "Put before every message.");
    pseudo["properties"]["suffix"] = string("]", "Put after every message.");
    pseudo["properties"]["skip_placeholders"] =
        boolean(true, "Leave %s, %d, %f and the other placeholders as they are.");

    json::Value direction;
    json::Array directions;
    for (const std::string_view each : kDirections) {
        directions.emplace_back(std::string(each));
    }
    direction["enum"] = std::move(directions);
    direction["default"] = "application_locale";
    direction["description"] =
        "Which way controls at the root lay out when they inherit: as the game's locale writes, "
        "left to right, right to left, or as the player's machine's locale writes.";
    schema["properties"]["pseudo"] = std::move(pseudo);
    schema["properties"]["layout_direction"] = std::move(direction);
    schema["properties"]["force_right_to_left"] =
        boolean(false, "Lay out every control right to left but those set to ltr, to check a "
                       "layout before a right-to-left translation exists.");
    json::Value remaps;
    remaps["type"] = "object";
    remaps["additionalProperties"]["type"] = "object";
    remaps["additionalProperties"]["additionalProperties"]["type"] = "string";
    remaps["description"] =
        "Localized asset and voice-over path remappings: maps a base project asset path to a "
        "locale -> localized project asset path object.";
    schema["properties"]["translation_remaps"] = std::move(remaps);
    return schema;
}

std::vector<json::ValidationError> validate_settings(const json::Value& settings,
                                                     std::string_view at) {
    std::vector<json::ValidationError> errors = json::validate(settings, settings_schema());
    for (json::ValidationError& error : errors) {
        error.path = std::string(at) + error.path;
    }
    if (!errors.empty()) {
        return errors;
    }
    if (const json::Value* translations = member(&settings, "translations");
        translations != nullptr) {
        const json::Array& files = translations->as_array();
        for (std::size_t i = 0; i < files.size(); ++i) {
            const std::string& path = files[i].as_string();
            const std::string pointer = std::string(at) + "/translations/" + std::to_string(i);
            if (!is_project_path(path)) {
                errors.push_back(
                    {pointer, "expected a project path, relative and separated by '/'"});
            } else if (!translation_suffix(path)) {
                errors.push_back({pointer, "expected a .csv, .po, .mo, .xlf or .xliff file"});
            }
        }
    }
    if (const json::Value* remaps = member(&settings, "translation_remaps");
        remaps != nullptr && remaps->is_object()) {
        auto escape_ptr = [](std::string_view token) {
            std::string escaped;
            escaped.reserve(token.size());
            for (const char c : token) {
                if (c == '~') {
                    escaped.append("~0");
                } else if (c == '/') {
                    escaped.append("~1");
                } else {
                    escaped.push_back(c);
                }
            }
            return escaped;
        };
        for (const auto& [src_path, by_locale] : remaps->as_object()) {
            const std::string base_ptr =
                std::string(at) + "/translation_remaps/" + escape_ptr(src_path);
            if (!is_project_path(src_path)) {
                errors.push_back(
                    {base_ptr, "expected a project path, relative and separated by '/'"});
            }
            if (!by_locale.is_object()) {
                continue;
            }
            std::set<std::string> seen_locales;
            for (const auto& [loc, target_val] : by_locale.as_object()) {
                const std::string loc_ptr = base_ptr + "/" + escape_ptr(loc);
                if (!is_locale(loc)) {
                    errors.push_back({loc_ptr, "expected a valid locale code"});
                } else {
                    const std::string normalized = standardize_locale(loc);
                    if (!seen_locales.insert(normalized).second) {
                        errors.push_back({loc_ptr, "duplicate locale remap after normalization"});
                    }
                }
                if (target_val.is_string() && !is_project_path(target_val.as_string())) {
                    errors.push_back(
                        {loc_ptr, "expected a project path, relative and separated by '/'"});
                }
            }
        }
    }
    return errors;
}

Settings parse_settings(const json::Value& settings) {
    Settings out;
    if (const json::Value* translations = member(&settings, "translations");
        translations != nullptr && translations->is_array()) {
        for (const json::Value& path : translations->as_array()) {
            if (path.is_string()) {
                out.translations.push_back(path.as_string());
            }
        }
    }
    read_string(&settings, "fallback", out.fallback);
    read_string(&settings, "test", out.test);
    const json::Value* pseudo = member(&settings, "pseudo");
    Pseudolocalization& p = out.pseudolocalization;
    read_bool(pseudo, "enabled", p.use_pseudolocalization);
    read_bool(pseudo, "replace_with_accents", p.replace_with_accents);
    read_bool(pseudo, "double_vowels", p.double_vowels);
    read_bool(pseudo, "fake_bidi", p.fake_bidi);
    read_bool(pseudo, "override", p.override);
    if (const json::Value* ratio = member(pseudo, "expansion_ratio");
        ratio != nullptr && ratio->is_number()) {
        p.expansion_ratio = ratio->as_double();
    }
    read_string(pseudo, "prefix", p.prefix);
    read_string(pseudo, "suffix", p.suffix);
    read_bool(pseudo, "skip_placeholders", p.skip_placeholders);
    if (const json::Value* direction = member(&settings, "layout_direction");
        direction != nullptr && direction->is_string()) {
        for (std::size_t i = 0; i < kDirections.size(); ++i) {
            if (kDirections[i] == direction->as_string()) {
                out.root_node_layout_direction = static_cast<RootDirection>(i);
            }
        }
    }
    read_bool(&settings, "force_right_to_left", out.force_right_to_left_layout_direction);
    if (const json::Value* remaps = member(&settings, "translation_remaps");
        remaps != nullptr && remaps->is_object()) {
        for (const auto& [src_path, by_locale] : remaps->as_object()) {
            if (!by_locale.is_object()) {
                continue;
            }
            auto& entries = out.remaps[src_path];
            for (const auto& [loc, target_val] : by_locale.as_object()) {
                if (target_val.is_string()) {
                    const std::string std_loc = standardize_locale(loc);
                    if (!std_loc.empty()) {
                        entries[std_loc] = target_val.as_string();
                    }
                }
            }
        }
    }
    return out;
}

std::string_view direction_name(RootDirection direction) {
    return kDirections[static_cast<std::size_t>(direction)];
}

std::string preferred_locale() {
    const std::string locale = platform::preferred_locale();
    return locale.empty() ? std::string("en") : locale;
}

void add_asset_types(asset::Assets& assets) {
    assets.add_type<TranslationFile>("translation", {".po", ".mo", ".xlf", ".xliff"},
                                     [](std::string_view text, std::string_view path) {
                                         return read_translation_file(asset::file_of(path), text);
                                     });
}

void install(world::World& world, asset::Assets& assets, const Settings& settings,
             std::string_view system_locale) {
    add_asset_types(assets);
    State* state = state_of(world);
    const bool first = state == nullptr;
    if (first) {
        auto made = std::make_shared<State>();
        state = made.get();
        world.ecs().ctx().emplace<std::shared_ptr<State>>(std::move(made));
    }
    const bool test_changed = [&]() {
        const std::scoped_lock lock(state->mutex);
        const bool changed = first || state->settings.test != settings.test;
        state->settings = settings;
        if (first) {
            std::string system = standardize_locale(system_locale);
            if (system.empty()) {
                system =
                    settings.fallback.size() >= 2 ? standardize_locale(settings.fallback) : "en";
            }
            state->system = std::move(system);
        }
        return changed;
    }();
    load_sources(*state, assets);
    {
        const std::scoped_lock lock(state->mutex);
        if (test_changed) {
            const std::string test = standardize_locale(settings.test);
            state->locale = !test.empty() ? test : state->system;
        }
        ++state->revision;
    }
}

Settings settings(const world::World& world) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return {};
    }
    const std::scoped_lock lock(state->mutex);
    return state->settings;
}

std::string locale(const world::World& world) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return "en";
    }
    const std::scoped_lock lock(state->mutex);
    return state->locale;
}

std::string system_locale(const world::World& world) {
    const State* state = state_of(world);
    return state != nullptr ? state->system : std::string("en");
}

void set_locale(world::World& world, std::string_view locale) {
    State* state = state_of(world);
    const std::string standard = standardize_locale(locale);
    if (state == nullptr || standard.empty()) {
        return;
    }
    {
        const std::scoped_lock lock(state->mutex);
        if (state->locale == standard) {
            return;
        }
        state->locale = standard;
        ++state->revision;
    }
    json::Value data;
    data["locale"] = standard;
    world.emit("translation_changed", {}, std::move(data));
}

std::string text_language(const world::World& world) {
    const State* state = state_of(world);
    if (state == nullptr ||
        (state->settings.translations.empty() && state->settings.test.empty())) {
        return {};
    }
    std::string language = locale(world);
    std::replace(language.begin(), language.end(), '_', '-');
    return language;
}

std::string tr(const world::World& world, std::string_view message, std::string_view context) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return std::string(message);
    }
    std::string out;
    {
        const std::scoped_lock lock(state->mutex);
        refresh(*state);
        const std::string* found = lookup(*state, [&](const Translation& translation) {
            return translation.message(message, context);
        });
        out = found != nullptr ? *found : std::string(message);
    }
    if (state->settings.pseudolocalization.use_pseudolocalization) {
        out = pseudolocalize(state->settings.pseudolocalization, out);
    }
    return out;
}

std::string tr_n(const world::World& world, std::string_view message, std::string_view plural,
                 int n, std::string_view context) {
    const State* state = state_of(world);
    const std::string_view source = n == 1 ? message : plural;
    if (state == nullptr) {
        return std::string(source);
    }
    std::string out;
    {
        const std::scoped_lock lock(state->mutex);
        refresh(*state);
        const std::string* found = lookup(*state, [&](const Translation& translation) {
            return translation.plural_message(message, n, context);
        });
        out = found != nullptr ? *found : std::string(source);
    }
    /* Departs from Godot's TranslationDomain::translate_plural
       (https://github.com/godotengine/godot/blob/master/core/string/translation_domain.cpp#L371),
       which skips pseudolocalization on plural lookups. */
    if (state->settings.pseudolocalization.use_pseudolocalization) {
        out = pseudolocalize(state->settings.pseudolocalization, out);
    }
    return out;
}

std::string tr_format(const world::World& world, std::string_view message, const FormatArgs& args,
                      std::string_view context) {
    const State* state = state_of(world);
    std::string pattern;
    std::string active = "en";
    if (state == nullptr) {
        pattern = std::string(message);
    } else {
        const std::scoped_lock lock(state->mutex);
        refresh(*state);
        active = state->locale;
        const std::string* found = lookup(*state, [&](const Translation& translation) {
            return translation.message(message, context);
        });
        pattern = found != nullptr ? *found : std::string(message);
    }
    auto formatted = format_icu_message(pattern, args, active);
    std::string out = formatted ? std::move(formatted).value() : std::move(pattern);
    if (state != nullptr && state->settings.pseudolocalization.use_pseudolocalization) {
        out = pseudolocalize(state->settings.pseudolocalization, out);
    }
    return out;
}

std::string remap_asset_path(const Settings& settings, std::string_view active_locale,
                             std::string_view path) {
    const auto it = settings.remaps.find(path);
    if (it == settings.remaps.end() || it->second.empty()) {
        return std::string(path);
    }
    auto pick_for = [&](std::string_view loc) -> const std::string* {
        if (loc.empty()) {
            return nullptr;
        }
        const std::string* best = nullptr;
        int best_score = 0;
        for (const auto& [candidate_loc, target] : it->second) {
            if (target.empty()) {
                continue;
            }
            const int score = compare_locales(loc, candidate_loc);
            if (score > best_score) {
                best_score = score;
                best = &target;
                if (score == 10) {
                    return best;
                }
            }
        }
        return best;
    };
    if (const std::string* hit = pick_for(active_locale); hit != nullptr) {
        return *hit;
    }
    if (settings.fallback.size() >= 2U) {
        if (const std::string* hit = pick_for(settings.fallback); hit != nullptr) {
            return *hit;
        }
    }
    return std::string(path);
}

std::string remap_asset_path(const world::World& world, std::string_view path) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return std::string(path);
    }
    const std::scoped_lock lock(state->mutex);
    return remap_asset_path(state->settings, state->locale, path);
}

std::vector<std::string> loaded_locales(const world::World& world) {
    std::vector<std::string> out;
    for (const Translation& translation : translations(world)) {
        if (std::ranges::find(out, translation.locale()) == out.end()) {
            out.push_back(translation.locale());
        }
    }
    return out;
}

std::vector<Translation> translations(const world::World& world) {
    std::vector<Translation> out;
    const State* state = state_of(world);
    if (state == nullptr) {
        return out;
    }
    const std::scoped_lock lock(state->mutex);
    refresh(*state);
    for (const Source& source : state->sources) {
        out.insert(out.end(), source.translations.begin(), source.translations.end());
    }
    return out;
}

std::uint64_t revision(const world::World& world) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return 0;
    }
    const std::scoped_lock lock(state->mutex);
    refresh(*state);
    return state->revision;
}

std::uint64_t source_scans(const world::World& world) {
    const State* state = state_of(world);
    if (state == nullptr) {
        return 0;
    }
    const std::scoped_lock lock(state->mutex);
    return state->source_scans;
}

std::vector<FileProblem> problems(const world::World& world) {
    std::vector<FileProblem> out;
    const State* state = state_of(world);
    if (state == nullptr) {
        return out;
    }
    const std::scoped_lock lock(state->mutex);
    refresh(*state);
    out = state->load_problems;
    for (const Source& source : state->sources) {
        out.insert(out.end(), source.problems.begin(), source.problems.end());
    }
    const std::vector<std::string>& files = state->settings.translations;
    std::ranges::stable_sort(out, {}, [&files](const FileProblem& problem) {
        return std::ranges::find(files, problem.file) - files.begin();
    });
    return out;
}

bool is_layout_rtl(const world::World& world, std::string_view direction, const bool* parent) {
    if (direction == "ltr") {
        return false;
    }
    if (direction == "rtl") {
        return true;
    }
    const State* state = state_of(world);
    if (state == nullptr) {
        return direction == "inherited" && parent != nullptr && *parent;
    }
    if (state->settings.force_right_to_left_layout_direction) {
        return true;
    }
    RootDirection mode = RootDirection::ApplicationLocale;
    if (direction == "system_locale") {
        mode = RootDirection::SystemLocale;
    } else if (direction == "inherited") {
        if (parent != nullptr) {
            return *parent;
        }
        mode = state->settings.root_node_layout_direction;
    }
    switch (mode) {
    case RootDirection::Ltr:
        return false;
    case RootDirection::Rtl:
        return true;
    case RootDirection::SystemLocale:
        return is_locale_right_to_left(state->system);
    case RootDirection::ApplicationLocale:
        break;
    }
    const std::scoped_lock lock(state->mutex);
    return is_locale_right_to_left(state->locale);
}

std::string pseudolocalize(const Pseudolocalization& settings, std::string_view message) {
    if (message.empty()) {
        return {};
    }
    std::u32string text = to_utf32(message);
    const std::size_t length = text.size();
    if (settings.override) {
        text = override_string(settings, text);
    }
    if (settings.double_vowels) {
        text = double_vowels(settings, text);
    }
    if (settings.replace_with_accents) {
        text = accented(settings, text);
    }
    if (settings.fake_bidi) {
        text = fake_bidi(settings, text);
    }
    const auto count = static_cast<std::size_t>(
        static_cast<float>(length) * static_cast<float>(settings.expansion_ratio) / 2.0F);
    const std::string underscores(count, '_');
    return settings.prefix + underscores + to_utf8(text) + underscores + settings.suffix;
}

}
