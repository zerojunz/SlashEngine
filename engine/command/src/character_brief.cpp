#include "character_brief.hpp"

#include "face_brief.hpp"
#include "values.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Built with -ffp-contract=off, so a brief's colors are the same everywhere.
namespace slash::command {
namespace {

struct Number {
    std::string_view word;
    float value;
};

// How tall and how heavy a word leans a character, 0 to 1 over the allowed range.
constexpr std::array<Number, 14> kHeights{{{"towering", 1.0F},
                                           {"giant", 1.0F},
                                           {"tall", 0.85F},
                                           {"lanky", 0.85F},
                                           {"lofty", 0.9F},
                                           {"short", 0.15F},
                                           {"small", 0.1F},
                                           {"petite", 0.1F},
                                           {"tiny", 0.0F},
                                           {"diminutive", 0.0F},
                                           {"squat", 0.1F},
                                           {"stumpy", 0.1F},
                                           {"average-height", 0.5F},
                                           {"medium-height", 0.5F}}};
constexpr std::array<Number, 18> kBuilds{{{"thin", 0.1F},
                                          {"slight", 0.1F},
                                          {"slender", 0.1F},
                                          {"slim", 0.15F},
                                          {"lean", 0.2F},
                                          {"wiry", 0.25F},
                                          {"stocky", 0.75F},
                                          {"stout", 0.8F},
                                          {"sturdy", 0.7F},
                                          {"broad", 0.8F},
                                          {"heavy", 0.9F},
                                          {"heavyset", 0.9F},
                                          {"burly", 0.9F},
                                          {"muscular", 0.85F},
                                          {"hulking", 1.0F},
                                          {"massive", 1.0F},
                                          {"athletic", 0.65F},
                                          {"average-build", 0.5F}}};

struct Named {
    std::string_view word;
    std::string_view value;
};

// Garment kinds (world::garment_kinds) by the words that name them.
constexpr std::array<Named, 41> kGarments{
    {{"shirt", "shirt"},       {"blouse", "shirt"},    {"tunic", "shirt"},   {"jacket", "jacket"},
     {"jerkin", "jacket"},     {"vest", "jacket"},     {"coat", "coat"},     {"overcoat", "coat"},
     {"greatcoat", "coat"},    {"robe", "robe"},       {"robes", "robe"},    {"dress", "dress"},
     {"gown", "dress"},        {"skirt", "skirt"},     {"pants", "pants"},   {"trousers", "pants"},
     {"breeches", "pants"},    {"shorts", "shorts"},   {"boots", "boots"},   {"boot", "boots"},
     {"shoes", "shoes"},       {"shoe", "shoes"},      {"gloves", "gloves"}, {"glove", "gloves"},
     {"hat", "hat"},           {"cap", "hat"},         {"hood", "hood"},     {"cowl", "hood"},
     {"helmet", "helmet"},     {"helm", "helmet"},     {"cape", "cape"},     {"cloak", "cape"},
     {"mantle", "cape"},       {"belt", "belt"},       {"armor", "armor"},   {"armour", "armor"},
     {"breastplate", "armor"}, {"chainmail", "armor"}, {"scarf", "scarf"},   {"muffler", "scarf"},
     {"cuirass", "armor"}}};

struct ColorWord {
    std::string_view word;
    Vec4 color;
    // A height or build word that is about a face feature or a mark that follows: the face
    // reader gets it, and it counts as understood if the face reader took no phrase from it.
    bool about_face = false;
};

constexpr std::array<ColorWord, 25> kColors{
    {{"red", {0.75F, 0.12F, 0.12F, 1.0F}},    {"scarlet", {0.85F, 0.12F, 0.1F, 1.0F}},
     {"crimson", {0.6F, 0.05F, 0.12F, 1.0F}}, {"maroon", {0.45F, 0.08F, 0.12F, 1.0F}},
     {"orange", {0.9F, 0.5F, 0.1F, 1.0F}},    {"yellow", {0.9F, 0.8F, 0.2F, 1.0F}},
     {"gold", {0.83F, 0.69F, 0.22F, 1.0F}},   {"golden", {0.83F, 0.69F, 0.22F, 1.0F}},
     {"green", {0.2F, 0.55F, 0.25F, 1.0F}},   {"olive", {0.45F, 0.5F, 0.2F, 1.0F}},
     {"teal", {0.1F, 0.5F, 0.5F, 1.0F}},      {"blue", {0.2F, 0.35F, 0.8F, 1.0F}},
     {"navy", {0.08F, 0.12F, 0.4F, 1.0F}},    {"purple", {0.5F, 0.2F, 0.6F, 1.0F}},
     {"violet", {0.55F, 0.3F, 0.8F, 1.0F}},   {"pink", {0.9F, 0.5F, 0.65F, 1.0F}},
     {"brown", {0.45F, 0.28F, 0.15F, 1.0F}},  {"tan", {0.75F, 0.6F, 0.4F, 1.0F}},
     {"black", {0.06F, 0.06F, 0.07F, 1.0F}},  {"white", {0.93F, 0.93F, 0.9F, 1.0F}},
     {"cream", {0.95F, 0.9F, 0.75F, 1.0F}},   {"grey", {0.5F, 0.5F, 0.52F, 1.0F}},
     {"gray", {0.5F, 0.5F, 0.52F, 1.0F}},     {"silver", {0.75F, 0.77F, 0.8F, 1.0F}},
     {"bronze", {0.65F, 0.42F, 0.2F, 1.0F}}}};

// A word before a color that darkens or lightens it: its mix toward black (negative) or white.
constexpr std::array<Number, 5> kShades{
    {{"dark", -0.45F}, {"light", 0.45F}, {"pale", 0.6F}, {"bright", 0.0F}, {"deep", -0.3F}}};

template <std::size_t N>
std::optional<float> number_of(const std::array<Number, N>& table, std::string_view word) {
    for (const Number& entry : table) {
        if (entry.word == word) {
            return entry.value;
        }
    }
    return std::nullopt;
}

std::optional<std::string_view> garment_of(std::string_view word) {
    for (const Named& entry : kGarments) {
        if (entry.word == word) {
            return entry.value;
        }
    }
    return std::nullopt;
}

// A word that names a part of a person: what the word before it is then about ("short beard",
// "blue eyes", "broad nose"), and not the person's height or clothes.
bool is_body_part(std::string_view word) {
    static constexpr std::array<std::string_view, 12> kParts{
        "hair",  "beard",   "skin",      "mustache", "moustache", "eyebrows",
        "brows", "stubble", "sideburns", "eyes",     "eye",       "teeth"};
    return is_face_feature_word(word) || std::ranges::find(kParts, word) != kParts.end();
}

enum class Kind : std::uint8_t { Other, Height, Build, Garment, Color, Shade };

struct Token {
    Kind kind = Kind::Other;
    float number = 0.0F;
    std::string_view kind_name; // a garment's kind
    Vec4 color;
    // A height or build word that is about a face feature or a mark that follows: the face
    // reader gets it, and it counts as understood if the face reader took no phrase from it.
    bool about_face = false;
};

// Hair and skin tones the color table has no entry for: colors in front of a feature, as the
// others are.
bool is_tone_word(std::string_view word) {
    static constexpr std::array<std::string_view, 8> kTones{
        "blond", "blonde", "auburn", "ginger", "raven", "chestnut", "platinum", "hazel"};
    return std::ranges::find(kTones, word) != kTones.end();
}

std::optional<Vec4> color_of(std::string_view word) {
    for (const ColorWord& entry : kColors) {
        if (entry.word == word) {
            return entry.color;
        }
    }
    return std::nullopt;
}

// What each word is to this reader.
std::vector<Token> classify(const std::vector<std::string>& words) {
    std::vector<Token> tokens(words.size());
    // Whether the word at i is about a face feature or a mark that follows it, past the colors
    // and shades between ("short grey hair", "a small scar").
    const auto blocked = [&](std::size_t i) {
        std::size_t next = i + 1;
        while (next < words.size() && (color_of(words[next]) || number_of(kShades, words[next]) ||
                                       is_tone_word(words[next]))) {
            ++next;
        }
        return next < words.size() && (is_body_part(words[next]) || is_face_mark_word(words[next]));
    };
    const auto is_color = [&](std::size_t i) {
        return i < words.size() && color_of(words[i]) && !blocked(i);
    };
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::string& word = words[i];
        Token& token = tokens[i];
        if (const auto garment = garment_of(word); garment) {
            token.kind = Kind::Garment;
            token.kind_name = *garment;
        } else if (is_color(i)) {
            token.kind = Kind::Color;
            token.color = *color_of(word);
        } else if (const auto shade = number_of(kShades, word); shade && is_color(i + 1)) {
            token.kind = Kind::Shade;
            token.number = *shade;
        } else if (const auto height = number_of(kHeights, word); height && !blocked(i)) {
            token.kind = Kind::Height;
            token.number = *height;
        } else if (const auto build = number_of(kBuilds, word); build && !blocked(i)) {
            token.kind = Kind::Build;
            token.number = *build;
        } else if (number_of(kHeights, word) || number_of(kBuilds, word)) {
            token.about_face = true;
        }
    }
    return tokens;
}

Vec4 shaded(Vec4 color, float shade) {
    const float to = shade < 0.0F ? 0.0F : 1.0F;
    const float by = std::abs(shade);
    const auto mix = [&](float c) { return c + ((to - c) * by); };
    return {static_cast<float>(rounded(mix(color.x))), static_cast<float>(rounded(mix(color.y))),
            static_cast<float>(rounded(mix(color.z))), color.w};
}

// An entry of the face reader's lists as the brief's word it starts at, searching on from where
// the last one was found.
std::size_t position_of(const std::string& entry, const std::vector<std::size_t>& face_positions,
                        const std::vector<std::string>& face_words, std::size_t& cursor) {
    const std::string first = entry.substr(0, entry.find(' '));
    for (std::size_t j = cursor; j < face_words.size(); ++j) {
        if (face_words[j] == first) {
            cursor = j;
            return face_positions[j];
        }
    }
    return face_positions.empty() ? 0 : face_positions.back() + 1;
}

} // namespace

CharacterWish read_character_brief(std::string_view brief) {
    CharacterWish wish;
    const std::vector<std::string> words = brief_words(brief);
    const std::vector<Token> tokens = classify(words);
    // The words this reader doesn't take, for the face reader, and where each was.
    std::vector<std::string> face_words;
    std::vector<std::size_t> face_positions;
    // Understood words with their place in the brief.
    std::vector<std::pair<std::size_t, std::string>> understood;
    const auto understand = [&](std::size_t at) {
        const bool seen = std::ranges::any_of(
            understood, [&](const auto& item) { return item.second == words[at]; });
        if (!seen) {
            understood.emplace_back(at, words[at]);
        }
    };
    std::optional<float> shade;
    std::vector<Vec4> pending; // color words with only filler and colors since
    const auto drop_pending = [&] {
        wish.colors.insert(wish.colors.end(), pending.begin(), pending.end());
        pending.clear();
    };
    for (std::size_t i = 0; i < words.size(); ++i) {
        const Token& token = tokens[i];
        switch (token.kind) {
        case Kind::Shade:
            shade = token.number;
            understand(i);
            continue;
        case Kind::Color:
            pending.push_back(shade ? shaded(token.color, *shade) : token.color);
            shade.reset();
            understand(i);
            continue;
        case Kind::Garment: {
            std::optional<Vec4> color;
            if (!pending.empty()) {
                color = pending.back();
                pending.pop_back();
            }
            drop_pending();
            const auto at = std::ranges::find(wish.garments, std::string(token.kind_name));
            if (at == wish.garments.end()) {
                wish.garments.emplace_back(token.kind_name);
                wish.garment_colors.push_back(color);
            } else if (color) {
                wish.garment_colors[static_cast<std::size_t>(at - wish.garments.begin())] = color;
            }
            understand(i);
            continue;
        }
        case Kind::Height:
            wish.height_lean = token.number;
            understand(i);
            break;
        case Kind::Build:
            wish.build_lean = token.number;
            understand(i);
            break;
        case Kind::Other:
            if (is_face_filler_word(words[i]) && !is_face_feature_word(words[i])) {
                // Filler keeps a color waiting for its garment, and goes on to the face reader
                // between the words it may modify.
                face_words.push_back(words[i]);
                face_positions.push_back(i);
                continue;
            }
            face_words.push_back(words[i]);
            face_positions.push_back(i);
            shade.reset();
            drop_pending();
            continue;
        }
        shade.reset();
        drop_pending();
    }
    drop_pending();
    for (std::size_t j = 0; j < face_words.size(); ++j) {
        if (j != 0) {
            wish.face_words += ' ';
        }
        wish.face_words += face_words[j];
    }
    wish.face = read_brief(wish.face_words);
    const Wish& face = wish.face;
    wish.face_understood = !face.understood.empty();
    std::size_t cursor = 0;
    std::vector<std::size_t> taken; // the brief's words the face reader's entries start at
    for (const std::string& entry : face.understood) {
        const std::size_t at = position_of(entry, face_positions, face_words, cursor);
        taken.push_back(at);
        const bool seen =
            std::ranges::any_of(understood, [&](const auto& item) { return item.second == entry; });
        if (!seen) {
            understood.emplace_back(at, entry);
        }
    }
    // "short grey hair", "a small scar": a height or build word about the face is a word read,
    // even though the face reader makes nothing of it alone.
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (tokens[i].about_face && std::ranges::find(taken, i) == taken.end()) {
            understand(i);
        }
    }
    std::ranges::stable_sort(understood,
                             [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [at, text] : understood) {
        wish.understood.push_back(std::move(text));
    }
    for (const std::string& entry : face.ignored) {
        // A word one reader understood (the first "red" of "a red coat and red eyes") isn't
        // ignored by the other.
        if (std::ranges::find(wish.ignored, entry) == wish.ignored.end() &&
            std::ranges::find(wish.understood, entry) == wish.understood.end()) {
            wish.ignored.push_back(entry);
        }
    }
    return wish;
}

} // namespace slash::command
