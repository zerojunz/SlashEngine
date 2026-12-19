#include "slash/scene3d/prop.hpp"

#include "prop_kinds.hpp"

#include "slash/core/assert.hpp"
#include "slash/core/json.hpp"
#include "slash/core/log.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/recipe.hpp"
#include "slash/world/character.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

// ---- Random numbers ----

// FNV-1a over the bytes of the text, 64 bits (command's hash_text, which scene3d can't include).
std::uint64_t hash_text(std::string_view text) {
    std::uint64_t h = 1469598103934665603ULL;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    return h;
}

// splitmix64, the same everywhere (as character.generate's).
struct Random {
    std::uint64_t state;

    std::uint64_t next() {
        state += 0x9e3779b97f4a7c15ULL;
        std::uint64_t z = state;
        z = (z ^ (z >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27U)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31U);
    }
    // In [0, 1).
    double unit() { return static_cast<double>(next() >> 40U) / 16777216.0; }
};

// ---- Words ----

// The words of a text: lowercase letters and digits, split by anything else (bytes of non-ASCII
// letters count as letters).
std::vector<std::string> words_of(std::string_view text) {
    std::vector<std::string> words;
    std::string word;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const bool letter = (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9') ||
                            (byte >= 'A' && byte <= 'Z') || byte >= 128;
        if (letter) {
            word.push_back(byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte - 'A' + 'a') : c);
        } else if (!word.empty()) {
            words.push_back(std::move(word));
            word.clear();
        }
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    return words;
}

std::string joined(const std::vector<std::string>& words, std::size_t first, std::size_t count) {
    std::string out;
    for (std::size_t i = first; i < first + count; ++i) {
        out += (out.empty() ? "" : " ") + words[i];
    }
    return out;
}

constexpr std::array<std::string_view, 10> kStopWords{"a",  "an", "the", "with", "and",
                                                      "of", "in", "on",  "some", "very"};

// A sized word: the parameters it puts at an end of their range. A word whose parameters the
// kind lacks is ignored. "length" stands for "depth" in a kind with no depth.
struct SizeWord {
    std::string_view word;
    std::vector<std::pair<std::string_view, float>> leans;
};

const std::vector<SizeWord>& size_words() {
    static const std::vector<SizeWord> words{
        {"tall", {{"height", 1.0F}}},
        {"short", {{"height", 0.0F}}},
        {"squat", {{"height", 0.0F}, {"width", 1.0F}}},
        {"wide", {{"width", 1.0F}}},
        {"narrow", {{"width", 0.0F}}},
        {"long", {{"depth", 1.0F}}},
        {"small",
         {{"height", 0.0F}, {"width", 0.0F}, {"depth", 0.0F}, {"radius", 0.0F}, {"length", 0.0F}}},
        {"large",
         {{"height", 1.0F}, {"width", 1.0F}, {"depth", 1.0F}, {"radius", 1.0F}, {"length", 1.0F}}},
        {"round", {{"radius", 1.0F}}},
    };
    return words;
}

constexpr std::array<std::string_view, 10> kMaterialWords{
    "wood", "oak", "pine", "iron", "brass", "stone", "marble", "cloth", "wicker", "painted"};
constexpr std::array<std::string_view, 11> kColorWords{"red",  "orange", "yellow", "green",
                                                       "blue", "purple", "white",  "black",
                                                       "grey", "gray",   "brown"};

struct AgeWord {
    std::string_view word;
    float age;
};
constexpr std::array<AgeWord, 5> kAgeWords{
    {{"new", 0.0F}, {"worn", 0.4F}, {"weathered", 0.6F}, {"old", 0.7F}, {"ancient", 0.9F}}};
constexpr std::array<std::string_view, 3> kWeatherWords{"rusty", "mossy", "dusty"};

const AgeWord* age_word(std::string_view word) {
    for (const AgeWord& entry : kAgeWords) {
        if (entry.word == word) {
            return &entry;
        }
    }
    return nullptr;
}

template <typename Range>
bool has_word(const Range& range, std::string_view word) {
    return std::ranges::find(range, word) != std::ranges::end(range);
}

constexpr std::array<std::string_view, 12> kNumberWords{"one",  "two", "three",  "four",
                                                        "five", "six", "seven",  "eight",
                                                        "nine", "ten", "eleven", "twelve"};

// The number a word says, if it says one: "three", "3" (1 to 12 in words, 1 to 99 in digits).
std::optional<int> number_of(std::string_view word) {
    for (std::size_t i = 0; i < kNumberWords.size(); ++i) {
        if (word == kNumberWords[i]) {
            return static_cast<int>(i) + 1;
        }
    }
    if (word.empty() || word.size() > 2 ||
        !std::ranges::all_of(word, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    const int value = word.size() == 1 ? word[0] - '0' : ((word[0] - '0') * 10) + (word[1] - '0');
    return value >= 1 ? std::optional<int>(value) : std::nullopt;
}

// ---- A kind's prop block ----

struct Range {
    double low = 0;
    double high = 0;
};
using Ranges = std::map<std::string, Range, std::less<>>;

const json::Value* prop_block(const json::Value& recipe) {
    const json::Value* prop = recipe.is_object() ? recipe.find("prop") : nullptr;
    return prop != nullptr && prop->is_object() ? prop : nullptr;
}

// The ranges that are well-formed pairs of numbers (parse_prop_kind reports the others).
Ranges ranges_of(const json::Value& prop) {
    Ranges out;
    const json::Value* ranges = prop.find("ranges");
    if (ranges == nullptr || !ranges->is_object()) {
        return out;
    }
    for (const auto& [name, range] : ranges->as_object()) {
        if (range.is_array() && range.as_array().size() == 2 && range.as_array()[0].is_number() &&
            range.as_array()[1].is_number()) {
            out[name] = {range.as_array()[0].as_double(), range.as_array()[1].as_double()};
        }
    }
    return out;
}

// A top-level part's node name, as recipes name them.
std::string part_name(const json::Value& part) {
    if (const json::Value* name = part.find("name"); name != nullptr && name->is_string()) {
        return name->as_string();
    }
    if (const json::Value* shape = part.find("shape"); shape != nullptr && shape->is_string()) {
        return shape->as_string();
    }
    return "combiner";
}

constexpr std::string_view kCollisionSuffix = "-convcolonly";

// The slot a material or color word with no slot after it applies to.
std::string primary_slot(const json::Value& prop) {
    if (const json::Value* primary = prop.find("primary");
        primary != nullptr && primary->is_string()) {
        return primary->as_string();
    }
    const json::Value* slots = prop.find("slots");
    if (slots != nullptr && slots->is_object() && !slots->as_object().empty()) {
        return slots->as_object().begin()->first;
    }
    return "";
}

// ---- The brief ----

// What one phrase of a brief does; the brief's phrases apply in the order they are read, so the
// later of two that set the same thing wins.
struct Effect {
    std::size_t at = 0;
    std::string phrase;
    std::vector<std::pair<std::string, float>> leans{}; // NOLINT(readability-redundant-member-init)
    std::string counted{};                              // NOLINT(readability-redundant-member-init)
    float count = 0;
    std::vector<std::string> add{};    // NOLINT(readability-redundant-member-init)
    std::vector<std::string> remove{}; // NOLINT(readability-redundant-member-init)
    std::string slot{};                // NOLINT(readability-redundant-member-init)
    std::string material{};            // NOLINT(readability-redundant-member-init)
    std::string condition{};           // NOLINT(readability-redundant-member-init)
    std::optional<float> age;
    bool weather = false;
};

// What became of a word of the brief: still free, part of a phrase, a word that needs no meaning
// (neither is ignored) or one the kind has no use for.
enum class State : std::uint8_t { Free, Used, Silent, Ignored };

struct Token {
    std::string word;
    State state = State::Free;
};

// The words that mean nothing in a brief for this kind: the stop words, its name, the words of
// its name and their plurals ("lamp post": lamp, post, lamppost, and each with an "s").
bool is_silent(std::string_view word, const PropKind& kind) {
    if (has_word(kStopWords, word)) {
        return true;
    }
    std::vector<std::string> own = words_of(kind.name);
    std::string run;
    for (const std::string& part : own) {
        run += part;
    }
    own.push_back(std::move(run));
    return std::ranges::any_of(own, [word](const std::string& name) {
        return !name.empty() && (word == name || (word.size() == name.size() + 1 &&
                                                  word.starts_with(name) && word.back() == 's'));
    });
}

float clamped_count(float number, const Ranges& ranges, const std::string& parameter) {
    double value = std::round(static_cast<double>(number));
    // Clamped after rounding, so a bound that isn't a whole number is never left.
    if (const auto found = ranges.find(parameter); found != ranges.end()) {
        value = std::clamp(value, found->second.low, found->second.high);
    }
    return static_cast<float>(value);
}

// The parameters a size word puts at an end of their range in a kind, if it has them.
std::vector<std::pair<std::string, float>> size_leans(const SizeWord& size, const Ranges& ranges) {
    std::vector<std::pair<std::string, float>> out;
    for (const auto& [parameter, lean] : size.leans) {
        if (ranges.contains(parameter)) {
            out.emplace_back(std::string(parameter), lean);
        }
    }
    // "long" is along depth, or along length in a kind with no depth.
    if (size.word == "long" && out.empty() && ranges.contains("length")) {
        out.emplace_back("length", 1.0F);
    }
    return out;
}

// Appends the names a kind word's field lists.
void names_of(const json::Value& meaning, std::string_view field, std::vector<std::string>& into) {
    const json::Value* names = meaning.find(field);
    if (names == nullptr || !names->is_array()) {
        return;
    }
    for (const json::Value& name : names->as_array()) {
        into.push_back(name.as_string());
    }
}

// A kind's own phrase and what it does.
struct KindWord {
    std::vector<std::string> words;
    const json::Value* meaning;
};

// The kind's phrases, longest first, in the order the file writes equals.
std::vector<KindWord> kind_words_of(const json::Value& prop) {
    std::vector<KindWord> out;
    const json::Value* known = prop.find("words");
    if (known == nullptr || !known->is_object()) {
        return out;
    }
    for (const auto& [phrase, meaning] : known->as_object()) {
        std::vector<std::string> words = words_of(phrase);
        if (!words.empty() && meaning.is_object()) {
            out.push_back({std::move(words), &meaning});
        }
    }
    std::ranges::stable_sort(
        out, [](const KindWord& a, const KindWord& b) { return a.words.size() > b.words.size(); });
    return out;
}

// Puts a kind phrase found at tokens[at...] in an effect, taking the number before a count word.
Effect effect_of(const KindWord& word, std::size_t at, std::vector<Token>& tokens,
                 const Ranges& ranges) {
    Effect effect;
    effect.at = at;
    effect.phrase = joined(word.words, 0, word.words.size());
    if (const json::Value* lean = word.meaning->find("lean");
        lean != nullptr && lean->is_object()) {
        for (const auto& [parameter, value] : lean->as_object()) {
            effect.leans.emplace_back(parameter, static_cast<float>(value.as_double()));
        }
    }
    names_of(*word.meaning, "add", effect.add);
    names_of(*word.meaning, "remove", effect.remove);
    if (const json::Value* count = word.meaning->find("count");
        count != nullptr && count->is_string() && at > 0 && tokens[at - 1].state == State::Free) {
        // The number written right before the word is part of the phrase.
        if (const auto number = number_of(tokens[at - 1].word)) {
            effect.counted = count->as_string();
            effect.count = clamped_count(static_cast<float>(*number), ranges, effect.counted);
            effect.phrase = tokens[at - 1].word + " " + effect.phrase;
            tokens[at - 1].state = State::Used;
            effect.at = at - 1;
        }
    }
    return effect;
}

// Finds a table word at tokens[i], which is free: what it does, or no effect for a word the
// tables lack. A word of the tables the kind can't use is put aside as ignored.
std::optional<Effect> table_effect(std::vector<Token>& tokens, std::size_t i, const Ranges& ranges,
                                   const std::string& primary,
                                   const std::vector<std::string>& slot_names) {
    Token& token = tokens[i];
    const std::string_view word = token.word;
    Effect effect;
    effect.at = i;
    effect.phrase = token.word;
    if (const auto size = std::ranges::find(size_words(), word, &SizeWord::word);
        size != size_words().end()) {
        effect.leans = size_leans(*size, ranges);
        if (effect.leans.empty()) {
            token.state = State::Ignored;
            return std::nullopt;
        }
    } else if (has_word(kMaterialWords, word) || has_word(kColorWords, word)) {
        effect.material = token.word;
        effect.slot = primary;
        // "iron trim": a slot named right after the word is the one it applies to.
        if (i + 1 < tokens.size() && tokens[i + 1].state == State::Free &&
            std::ranges::find(slot_names, tokens[i + 1].word) != slot_names.end()) {
            effect.slot = tokens[i + 1].word;
            effect.phrase += " " + tokens[i + 1].word;
            tokens[i + 1].state = State::Used;
        }
        if (effect.slot.empty()) {
            token.state = State::Ignored;
            return std::nullopt;
        }
    } else if (const AgeWord* age = age_word(word); age != nullptr) {
        effect.condition = token.word;
        effect.age = age->age;
    } else if (has_word(kWeatherWords, word)) {
        effect.condition = token.word;
        effect.weather = true;
    } else {
        return std::nullopt;
    }
    token.state = State::Used;
    return effect;
}

// Puts an effect in the wish.
void apply(const Effect& effect, PropWish& wish) {
    if (std::ranges::find(wish.understood, effect.phrase) == wish.understood.end()) {
        wish.understood.push_back(effect.phrase);
    }
    for (const auto& [parameter, lean] : effect.leans) {
        wish.leans[parameter] = lean;
    }
    if (!effect.counted.empty()) {
        wish.counts[effect.counted] = effect.count;
    }
    for (const std::string& name : effect.add) {
        if (std::ranges::find(wish.add, name) == wish.add.end()) {
            wish.add.push_back(name);
        }
    }
    for (const std::string& name : effect.remove) {
        if (std::ranges::find(wish.remove, name) == wish.remove.end()) {
            wish.remove.push_back(name);
        }
    }
    if (!effect.material.empty()) {
        wish.slot_materials[effect.slot] = effect.material;
    }
    if (!effect.condition.empty()) {
        wish.condition = effect.condition;
        if (effect.age) {
            wish.age = effect.age;
        }
        if (effect.weather &&
            std::ranges::find(wish.weather, effect.condition) == wish.weather.end()) {
            wish.weather.push_back(effect.condition);
        }
    }
}

} // namespace

PropWish read_prop_brief(std::string_view brief, const PropKind& kind) {
    PropWish wish;
    const json::Value* prop = prop_block(kind.recipe);
    if (prop == nullptr) {
        return wish;
    }
    const Ranges ranges = ranges_of(*prop);
    const std::string primary = primary_slot(*prop);
    std::vector<std::string> slot_names;
    if (const json::Value* slots = prop->find("slots"); slots != nullptr && slots->is_object()) {
        for (const auto& entry : slots->as_object()) {
            slot_names.push_back(entry.first);
        }
    }
    std::vector<Token> tokens;
    for (std::string& word : words_of(brief)) {
        tokens.push_back({std::move(word), State::Free});
    }

    std::vector<Effect> effects;
    // The kind's own phrases first, longest first; a word one uses is used up.
    for (const KindWord& word : kind_words_of(*prop)) {
        const std::size_t length = word.words.size();
        for (std::size_t i = 0; i + length <= tokens.size(); ++i) {
            bool matches = true;
            for (std::size_t j = 0; j < length && matches; ++j) {
                matches = tokens[i + j].state == State::Free && tokens[i + j].word == word.words[j];
            }
            if (matches) {
                effects.push_back(effect_of(word, i, tokens, ranges));
                for (std::size_t j = 0; j < length; ++j) {
                    tokens[i + j].state = State::Used;
                }
            }
        }
    }
    // Then the shared tables.
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i].state != State::Free) {
            continue;
        }
        if (auto effect = table_effect(tokens, i, ranges, primary, slot_names)) {
            effects.push_back(std::move(*effect));
        } else if (tokens[i].state == State::Free && is_silent(tokens[i].word, kind)) {
            tokens[i].state = State::Silent;
        }
    }
    // The phrases apply as the brief reads them, so the later of two that set one thing wins.
    std::ranges::stable_sort(effects, [](const Effect& a, const Effect& b) { return a.at < b.at; });
    for (const Effect& effect : effects) {
        apply(effect, wish);
    }
    for (const Token& token : tokens) {
        if ((token.state == State::Free || token.state == State::Ignored) &&
            std::ranges::find(wish.ignored, token.word) == wish.ignored.end()) {
            wish.ignored.push_back(token.word);
        }
    }
    return wish;
}

namespace {

Error invalid(const std::string& at, const std::string& message) {
    return make_error(ErrorCode::InvalidArgument, at + ": " + message);
}

std::string quote(std::string_view text) {
    return "\"" + std::string(text) + "\"";
}

// "the recipe has no <what> <name>", with the closest of names.
std::string lacks(std::string_view what, std::string_view name,
                  const std::vector<std::string>& names) {
    std::string message = "the recipe has no " + std::string(what) + " " + quote(name);
    if (const std::string_view near = closest_match(name, names); !near.empty()) {
        message += " (did you mean " + quote(near) + "?)";
    }
    return message;
}

std::vector<std::string> keys_of(const json::Value* object) {
    std::vector<std::string> keys;
    if (object != nullptr && object->is_object()) {
        for (const auto& entry : object->as_object()) {
            keys.push_back(entry.first);
        }
    }
    return keys;
}

// The names of a recipe's top-level parts.
std::vector<std::string> top_level_parts(const json::Value& recipe) {
    std::vector<std::string> names;
    const json::Value* parts = recipe.find("parts");
    if (parts != nullptr && parts->is_array()) {
        for (const json::Value& part : parts->as_array()) {
            if (part.is_object()) {
                names.push_back(part_name(part));
            }
        }
    }
    return names;
}

// Checks a words entry's lists of names against what they must name.
Result<void> check_names(const json::Value& meaning, std::string_view field, std::string_view what,
                         const std::vector<std::string>& known, const std::string& at) {
    const json::Value* names = meaning.find(field);
    if (names == nullptr) {
        return {};
    }
    if (!names->is_array()) {
        return invalid(at + "/" + std::string(field), "must be a list of names");
    }
    for (std::size_t i = 0; i < names->as_array().size(); ++i) {
        const json::Value& name = names->as_array()[i];
        const std::string where = at + "/" + std::string(field) + "/" + std::to_string(i);
        if (!name.is_string()) {
            return invalid(where, "must be a name");
        }
        if (std::ranges::find(known, name.as_string()) == known.end()) {
            return invalid(where, lacks(what, name.as_string(), known));
        }
    }
    return {};
}

// The index in "/parts/<index>/...", or none for a pointer elsewhere.
std::optional<std::size_t> part_index_of(std::string_view pointer, std::string_view& rest) {
    constexpr std::string_view kPrefix = "/parts/";
    if (!pointer.starts_with(kPrefix)) {
        return std::nullopt;
    }
    pointer.remove_prefix(kPrefix.size());
    std::size_t length = 0;
    std::size_t index = 0;
    while (length < pointer.size() && pointer[length] >= '0' && pointer[length] <= '9') {
        index = (index * 10) + static_cast<std::size_t>(pointer[length] - '0');
        ++length;
    }
    if (length == 0) {
        return std::nullopt;
    }
    rest = pointer.substr(length);
    return index;
}

// Checks the extras as the parts a word adds: the recipe with every extra appended to its parts
// and no prop block, validated with no files. The first error in an extra is reported at
// /prop/extras/<name> and the rest of its pointer. (validate_model_recipe skips the prop block,
// so an extra that names a missing parameter or material would pass otherwise.)
Result<void> check_extras(const json::Value& recipe, const json::Object& extras) {
    json::Value copy = recipe;
    copy.as_object().erase("prop");
    json::Value* parts = copy.find("parts");
    if (parts == nullptr || !parts->is_array()) {
        return {};
    }
    const std::size_t first = parts->as_array().size();
    std::vector<std::string> names;
    for (const auto& [name, part] : extras) {
        names.push_back(name);
        parts->as_array().push_back(part);
    }
    for (const json::ValidationError& error : validate_model_recipe(copy)) {
        std::string_view rest;
        const std::optional<std::size_t> index = part_index_of(error.path, rest);
        if (index.has_value() && *index >= first && *index - first < names.size()) {
            return invalid("/prop/extras/" + json::pointer_escape(names[*index - first]) +
                               std::string(rest),
                           error.message);
        }
    }
    return {};
}

Result<void> check_word(const json::Value& recipe, const json::Value& prop, const Ranges& ranges,
                        const std::string& phrase, const json::Value& meaning) {
    const std::string at = "/prop/words/" + json::pointer_escape(phrase);
    const std::vector<std::string> tokens = words_of(phrase);
    if (tokens.empty() || joined(tokens, 0, tokens.size()) != phrase) {
        return invalid(at, "write a word as lowercase words with one space between them, as "
                           "\"iron bands\"");
    }
    if (!meaning.is_object()) {
        return invalid(at, "must be an object with lean, add, remove or count");
    }
    std::vector<std::string> parameters;
    for (const auto& entry : ranges) {
        parameters.push_back(entry.first);
    }
    if (const json::Value* lean = meaning.find("lean"); lean != nullptr) {
        if (!lean->is_object()) {
            return invalid(at + "/lean", "must be an object of parameters and fractions");
        }
        for (const auto& [parameter, fraction] : lean->as_object()) {
            const std::string where = at + "/lean/" + json::pointer_escape(parameter);
            if (!ranges.contains(parameter)) {
                return invalid(where, lacks("parameter with a range", parameter, parameters));
            }
            if (!fraction.is_number() || fraction.as_double() < 0 || fraction.as_double() > 1) {
                return invalid(where, "must be a fraction from 0 to 1");
            }
        }
    }
    const std::vector<std::string> extras = keys_of(prop.find("extras"));
    if (auto added = check_names(meaning, "add", "extra", extras, at); !added) {
        return added;
    }
    if (auto removed =
            check_names(meaning, "remove", "top-level part", top_level_parts(recipe), at);
        !removed) {
        return removed;
    }
    if (const json::Value* count = meaning.find("count"); count != nullptr) {
        if (!count->is_string()) {
            return invalid(at + "/count", "must name a parameter");
        }
        if (!ranges.contains(count->as_string())) {
            return invalid(at + "/count",
                           lacks("parameter with a range", count->as_string(), parameters));
        }
    }
    return {};
}

} // namespace

Result<PropKind> parse_prop_kind(std::string name, const json::Value& recipe) {
    if (name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a kind needs a name");
    }
    const json::Value* prop = prop_block(recipe);
    if (prop == nullptr) {
        return invalid("/prop", "a kind's recipe needs a prop block");
    }
    const json::Value* group = prop->find("group");
    if (group == nullptr || !group->is_string() || group->as_string().empty()) {
        return invalid("/prop/group", "a kind needs a group, such as \"containers\"");
    }
    const json::Value* slots = prop->find("slots");
    if (slots == nullptr || !slots->is_object()) {
        return invalid("/prop/slots", "a kind needs slots, its materials by name with the word "
                                      "each starts as");
    }
    const std::vector<std::string> materials = keys_of(recipe.find("materials"));
    for (const auto& [slot, word] : slots->as_object()) {
        const std::string at = "/prop/slots/" + json::pointer_escape(slot);
        if (std::ranges::find(materials, slot) == materials.end()) {
            return invalid(at, lacks("material", slot, materials));
        }
        if (!word.is_null() && (!word.is_string() || word.as_string().empty())) {
            return invalid(at, "must be a material word, such as \"wood\", or null");
        }
    }
    if (const json::Value* primary = prop->find("primary"); primary != nullptr) {
        if (!primary->is_string() || slots->find(primary->as_string()) == nullptr) {
            return invalid("/prop/primary", "must name one of the slots");
        }
    }
    const json::Value* parameters = recipe.find("parameters");
    Ranges ranges;
    if (const json::Value* written = prop->find("ranges"); written != nullptr) {
        if (!written->is_object()) {
            return invalid("/prop/ranges", "must be an object of [low, high] pairs");
        }
        for (const auto& [parameter, range] : written->as_object()) {
            const std::string at = "/prop/ranges/" + json::pointer_escape(parameter);
            const json::Value* value =
                parameters != nullptr ? parameters->find(parameter) : nullptr;
            if (value == nullptr || !value->is_number()) {
                return invalid(at, lacks("numeric parameter", parameter, keys_of(parameters)));
            }
            if (!range.is_array() || range.as_array().size() != 2 ||
                !range.as_array()[0].is_number() || !range.as_array()[1].is_number()) {
                return invalid(at, "must be [low, high]");
            }
            const double low = range.as_array()[0].as_double();
            const double high = range.as_array()[1].as_double();
            if (low > high) {
                return invalid(at, "low " + json::write(range.as_array()[0]) +
                                       " must not be above high " +
                                       json::write(range.as_array()[1]));
            }
            if (low > value->as_double() || value->as_double() > high) {
                return invalid(at, "the parameter's value " + json::write(*value) +
                                       " must be between low and high");
            }
            ranges[parameter] = {low, high};
        }
    }
    if (const json::Value* extras = prop->find("extras"); extras != nullptr) {
        if (!extras->is_object()) {
            return invalid("/prop/extras", "must be an object of parts");
        }
        for (const auto& [extra, part] : extras->as_object()) {
            if (!part.is_object()) {
                return invalid("/prop/extras/" + json::pointer_escape(extra), "must be a part");
            }
        }
        if (const auto checked = check_extras(recipe, extras->as_object()); !checked) {
            return checked.error();
        }
    }
    if (const json::Value* words = prop->find("words"); words != nullptr) {
        if (!words->is_object()) {
            return invalid("/prop/words", "must be an object of words");
        }
        for (const auto& [phrase, meaning] : words->as_object()) {
            if (const auto checked = check_word(recipe, *prop, ranges, phrase, meaning); !checked) {
                return checked.error();
            }
        }
    }
    const std::vector<std::string> parts = top_level_parts(recipe);
    if (!std::ranges::any_of(
            parts, [](const std::string& part) { return part.ends_with(kCollisionSuffix); })) {
        return invalid("/parts", "a kind needs a top-level part whose name ends in \"" +
                                     std::string(kCollisionSuffix) + "\", its collision");
    }
    const json::Value* checks = recipe.find("checks");
    if (checks == nullptr || checks->find("max_triangles") == nullptr) {
        return invalid("/checks/max_triangles", "a kind needs a triangle budget");
    }
    return PropKind{std::move(name), group->as_string(), recipe};
}

std::span<const PropKind> builtin_prop_kinds() {
    static const std::vector<PropKind> kinds = [] {
        std::vector<PropKind> out;
        for (const detail::PropKindText& entry : detail::prop_kind_texts()) {
            auto recipe = json::parse(entry.text);
            if (!recipe) {
                log::error("built-in prop kind does not parse",
                           {{"kind", entry.name}, {"error", recipe.error().message}});
            }
            SLASH_ASSERT(recipe.ok(), "a built-in prop kind is not JSON");
            auto kind = parse_prop_kind(std::string(entry.name), recipe.value());
            if (!kind) {
                log::error("built-in prop kind is wrong",
                           {{"kind", entry.name}, {"error", kind.error().message}});
            }
            SLASH_ASSERT(kind.ok(), "a built-in prop kind does not check");
            out.push_back(std::move(kind).value());
        }
        return out;
    }();
    return kinds;
}

namespace {

double rounded(double value) {
    return std::round(value * 1000.0) / 1000.0;
}

bool is_whole(double value) {
    return std::floor(value) == value;
}

} // namespace

Result<json::Value> make_prop_recipe(const PropKind& kind, const PropWish& wish,
                                     std::uint64_t seed) {
    json::Value out = kind.recipe;
    const json::Value* prop = prop_block(kind.recipe);
    if (prop == nullptr) {
        return invalid("/prop", "the kind's recipe has no prop block");
    }
    // Every ranged parameter is drawn, in name order, so a lean or a count moves no other draw.
    Random random{hash_text(kind.name) ^ (seed * 0x9e3779b97f4a7c15ULL)};
    json::Value* parameters = out.find("parameters");
    for (const auto& [name, range] : ranges_of(*prop)) {
        const double draw = random.unit();
        json::Value* value = parameters != nullptr ? parameters->find(name) : nullptr;
        if (value == nullptr) {
            continue;
        }
        // A parameter is a whole number (a count of shelves) when its value and both ends of its
        // range are written as whole numbers; one with a fractional end is drawn as a real.
        const bool whole = value->is_int() && is_whole(range.low) && is_whole(range.high);
        double number =
            whole ? std::min(std::floor(range.low + (draw * (range.high - range.low + 1))),
                             range.high)
                  : range.low + (draw * (range.high - range.low));
        if (const auto lean = wish.leans.find(name); lean != wish.leans.end()) {
            number = range.low + (static_cast<double>(lean->second) * (range.high - range.low));
        }
        if (const auto count = wish.counts.find(name); count != wish.counts.end()) {
            // Rounded, then held in the range, so a fractional end is never left.
            number =
                std::clamp(std::round(static_cast<double>(count->second)), range.low, range.high);
        }
        *value = whole ? json::Value(static_cast<std::int64_t>(std::llround(number)))
                       : json::Value(rounded(number));
    }
    json::Value* written = out.find("parts");
    if (written == nullptr || !written->is_array()) {
        return invalid("/parts", "the kind's recipe has no parts");
    }
    json::Array& parts = written->as_array();
    const json::Value* extras = prop->find("extras");
    for (const std::string& name : wish.add) {
        const json::Value* extra = extras != nullptr ? extras->find(name) : nullptr;
        if (extra == nullptr) {
            return invalid("/prop/extras/" + json::pointer_escape(name),
                           lacks("extra", name, keys_of(extras)));
        }
        parts.push_back(*extra);
    }
    for (const std::string& name : wish.remove) {
        const auto found = std::ranges::find_if(
            parts, [&name](const json::Value& part) { return part_name(part) == name; });
        if (found == parts.end()) {
            return invalid("/parts", lacks("top-level part", name, top_level_parts(out)));
        }
        parts.erase(found);
        // Points that sit on a part that is gone go with it.
        if (json::Value* points = out.find("points"); points != nullptr && points->is_array()) {
            std::erase_if(points->as_array(), [&name](const json::Value& point) {
                const json::Value* on = point.find("part");
                return on != nullptr && on->is_string() && on->as_string() == name;
            });
        }
    }
    out["prop"] = json::Object{{"kind", kind.name}, {"seed", seed}};
    return out;
}

// ---- Materials and weathering ----

namespace {

// What a material word looks like: sRGB albedo (as albedo_color), roughness and metallic.
struct Look {
    std::array<double, 3> albedo;
    double roughness;
    double metallic;
};

// The material words and the ten colors, which are painted in that color. Plain "painted" is a
// cream, and a word in no table is painted too, since a project kind's slot may hold any word.
const std::map<std::string, Look, std::less<>>& look_table() {
    static const std::map<std::string, Look, std::less<>> table{
        {"wood", {{0.42, 0.27, 0.15}, 0.7, 0.0}},    {"oak", {{0.36, 0.23, 0.12}, 0.65, 0.0}},
        {"pine", {{0.55, 0.4, 0.22}, 0.7, 0.0}},     {"iron", {{0.35, 0.35, 0.37}, 0.45, 1.0}},
        {"brass", {{0.78, 0.58, 0.22}, 0.35, 1.0}},  {"stone", {{0.46, 0.45, 0.42}, 0.85, 0.0}},
        {"marble", {{0.85, 0.84, 0.82}, 0.3, 0.0}},  {"cloth", {{0.7, 0.62, 0.5}, 0.95, 0.0}},
        {"wicker", {{0.62, 0.47, 0.26}, 0.85, 0.0}}, {"painted", {{0.85, 0.8, 0.7}, 0.55, 0.0}},
        {"red", {{0.7, 0.1, 0.08}, 0.55, 0.0}},      {"orange", {{0.85, 0.4, 0.06}, 0.55, 0.0}},
        {"yellow", {{0.9, 0.75, 0.1}, 0.55, 0.0}},   {"green", {{0.15, 0.5, 0.15}, 0.55, 0.0}},
        {"blue", {{0.12, 0.25, 0.7}, 0.55, 0.0}},    {"purple", {{0.4, 0.15, 0.55}, 0.55, 0.0}},
        {"white", {{0.9, 0.9, 0.9}, 0.55, 0.0}},     {"black", {{0.05, 0.05, 0.05}, 0.55, 0.0}},
        {"grey", {{0.5, 0.5, 0.5}, 0.55, 0.0}},      {"gray", {{0.5, 0.5, 0.5}, 0.55, 0.0}},
        {"brown", {{0.35, 0.2, 0.1}, 0.55, 0.0}},
    };
    return table;
}

// How near a palette color must be to replace a material's own: an Oklab difference of 0.12, which
// world::color_difference counts times 100.
constexpr float kPaletteReach = 12.0F;

json::Value numbers(const std::array<double, 3>& values) {
    return json::Array{rounded(values[0]), rounded(values[1]), rounded(values[2])};
}

} // namespace

json::Value prop_material(std::string_view material_word, std::span<const Vec4> palette,
                          std::uint64_t seed) {
    const auto& table = look_table();
    // "gray" is "grey", and a word in no table is plain painted, seeded as it is.
    auto found =
        table.find(material_word == "gray" ? std::string("grey") : std::string(material_word));
    if (found == table.end()) {
        found = table.find("painted");
    }
    const Look& look = found->second;

    Random random{hash_text(found->first) ^ (seed * 0x9e3779b97f4a7c15ULL)};
    const double scale = 1.0 + ((random.unit() - 0.5) * 0.08);
    std::array<double, 3> albedo{};
    for (std::size_t i = 0; i < 3; ++i) {
        albedo[i] = std::clamp(look.albedo[i] * scale, 0.0, 1.0);
    }

    const Vec4 own{static_cast<float>(albedo[0]), static_cast<float>(albedo[1]),
                   static_cast<float>(albedo[2]), 1.0F};
    float nearest = kPaletteReach;
    for (const Vec4& color : palette) {
        const float difference = world::color_difference(own, {color.x, color.y, color.z, 1.0F});
        if (difference <= nearest) {
            nearest = difference;
            albedo = {color.x, color.y, color.z};
        }
    }

    json::Value material;
    material["format"] = 1;
    json::Array color = numbers(albedo).as_array();
    color.emplace_back(1.0);
    material["albedo_color"] = std::move(color);
    if (look.metallic != 0.0) {
        material["metallic"] = look.metallic;
    }
    if (look.roughness != 1.0) {
        material["roughness"] = look.roughness;
    }
    return material;
}

namespace {

// A number of a material document, or the field's default.
double material_number(const json::Value& material, std::string_view field, double fallback) {
    const json::Value* value = material.find(field);
    return value != nullptr && value->is_number() ? value->as_double() : fallback;
}

// A base layer's fill, from a slot's material document.
json::Value fill_of(const json::Value& material) {
    std::array<double, 3> albedo{1.0, 1.0, 1.0};
    const json::Value* color = material.find("albedo_color");
    if (color != nullptr && color->is_array() && color->as_array().size() >= 3) {
        for (std::size_t i = 0; i < 3; ++i) {
            if (color->as_array()[i].is_number()) {
                albedo[i] = color->as_array()[i].as_double();
            }
        }
    }
    json::Value fill;
    fill["albedo"] = numbers(albedo);
    fill["roughness"] = material_number(material, "roughness", 1.0);
    fill["metallic"] = material_number(material, "metallic", 0.0);
    return fill;
}

} // namespace

std::optional<json::Value> prop_paint(const PropWish& wish, std::string_view model_path,
                                      const std::map<std::string, json::Value>& slot_materials) {
    if (!wish.condition) {
        return std::nullopt;
    }
    json::Value stack;
    stack["format"] = 1;
    stack["type"] = "paint";
    stack["model"] = std::string(model_path);
    stack["size"] = 512;
    json::Array layers;
    for (const auto& [slot, material] : slot_materials) {
        json::Value layer;
        layer["name"] = slot;
        layer["fill"] = fill_of(material);
        if (!layers.empty()) {
            layer["mask"]["material"] = slot;
        }
        layers.push_back(std::move(layer));
    }
    json::Value weather;
    weather["name"] = "weather";
    json::Value& settings = weather["weather"];
    settings = json::Object{};
    if (wish.age) {
        settings["age"] = rounded(static_cast<double>(*wish.age));
    }
    for (const auto& [word, setting] :
         {std::pair<std::string_view, std::string_view>{"rusty", "rust"},
          {"mossy", "moss"},
          {"dusty", "dust"}}) {
        if (std::ranges::find(wish.weather, word) != wish.weather.end()) {
            settings[setting] = 1;
        }
    }
    layers.push_back(std::move(weather));
    stack["layers"] = std::move(layers);
    return stack;
}

} // namespace slash::scene3d
