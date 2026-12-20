#include "slash/asset/assets.hpp"
#include "slash/command/builtin.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/l10n/locale.hpp"
#include "slash/l10n/translation.hpp"
#include "slash/platform/file.hpp"
#include "slash/runtime/project.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace command = slash::command;
namespace json = slash::json;
namespace l10n = slash::l10n;
namespace world = slash::world;

namespace {

json::Value parse(std::string_view text) {
    auto parsed = json::parse(text);
    REQUIRE_MESSAGE(parsed.ok(), std::string(text));
    return std::move(parsed).value();
}

std::string compact(const json::Value& value) {
    return json::write(value, json::Style::Compact);
}

void put32(std::string& out, std::uint32_t value) {
    for (int i = 0; i < 4; ++i) {
        out += static_cast<char>((value >> (8 * i)) & 0xFFU);
    }
}

std::string mo_file(const std::vector<std::pair<std::string, std::string>>& entries) {
    const auto count = static_cast<std::uint32_t>(entries.size());
    const std::uint32_t originals = 28;
    const std::uint32_t translations = originals + (count * 8);
    std::uint32_t data = translations + (count * 8);
    std::string out;
    put32(out, 0x950412DEU);
    put32(out, 0);
    put32(out, count);
    put32(out, originals);
    put32(out, translations);
    put32(out, 0);
    put32(out, data);
    std::string strings;
    std::string original_table;
    std::string translation_table;
    for (const auto& [source, translated] : entries) {
        put32(original_table, static_cast<std::uint32_t>(source.size()));
        put32(original_table, data + static_cast<std::uint32_t>(strings.size()));
        strings += source;
        strings += '\0';
    }
    for (const auto& [source, translated] : entries) {
        put32(translation_table, static_cast<std::uint32_t>(translated.size()));
        put32(translation_table, data + static_cast<std::uint32_t>(strings.size()));
        strings += translated;
        strings += '\0';
    }
    return out + original_table + translation_table + strings;
}

struct Project {
    std::filesystem::path root;
    world::ComponentRegistry components;
    command::Registry commands;
    std::unique_ptr<command::Session> session;

    Project(std::string_view name, std::string_view settings,
            const std::vector<std::pair<std::string, std::string>>& files, std::string_view scene) {
        root = std::filesystem::path("l10n_test_") += std::string(name);
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        write("project.json", R"({"format": 1, "name": "Menu", "main_scene": "main.scene.json",
                                  "ui": {"system_font_fallback": false},
                                  "window": {"width": 320, "height": 180},
                                  "localization": )" +
                                  std::string(settings) + "}");
        for (const auto& [file, text] : files) {
            write(file, text);
        }
        write("main.scene.json", R"({"format": 1, "entities": )" + std::string(scene) + "}");
        world::register_builtin_components(components);
        command::register_builtin_commands(commands);
        session = std::make_unique<command::Session>(
            components, commands, command::SessionOptions{.project_root = root.string()});
        REQUIRE(call("scene.open", R"({"path": "main.scene.json"})").ok);
    }

    void write(const std::string& file, const std::string& text) const {
        std::filesystem::create_directories((root / file).parent_path());
        REQUIRE(slash::platform::write_file((root / file).string(), text).ok());
    }

    command::Reply call(std::string_view name, std::string_view params) {
        command::Reply reply = session->call(name, parse(params));
        return reply;
    }

    std::string shown(std::string_view ids) {
        command::Reply reply = call("ui.layout", R"({"ids": )" + std::string(ids) + "}");
        REQUIRE_MESSAGE(reply.ok, reply.message);
        std::string out;
        for (const json::Value& control : reply.value.find("controls")->as_array()) {
            if (!out.empty()) {
                out += "; ";
            }
            out += control.find("id")->as_string() + ":";
            if (const json::Value* lines = control.find("lines"); lines != nullptr) {
                for (const json::Value& line : lines->as_array()) {
                    out += " " + line.as_string();
                }
            }
            if (const json::Value* rtl = control.find("rtl"); rtl != nullptr && rtl->as_bool()) {
                out += " (rtl)";
            }
        }
        return out;
    }

    world::World& world() { return session->world(); }
};

constexpr std::string_view kMenuCsv = "keys,fr,ar\n"
                                      "Play,Jouer,العب\n"
                                      "Quit,Quitter,خروج\n"
                                      "Hint,Astuce,تلميح\n"
                                      "Easy,Facile,سهل\n"
                                      "Hard,Difficile,صعب\n";

}

TEST_CASE("locales are standardized and compared") {
    CHECK(l10n::standardize_locale("en-US") == "en_US");
    CHECK(l10n::standardize_locale("en-us") == "en");
    CHECK(l10n::standardize_locale("pt_BR") == "pt_BR");
    CHECK(l10n::standardize_locale("zh-TW", true) == "zh_Hant_TW");
    CHECK(l10n::standardize_locale("zh_Hans") == "zh_Hans");
    CHECK(l10n::standardize_locale("sr@latin") == "sr_Latn");
    CHECK(l10n::standardize_locale("iw") == "he");
    CHECK(l10n::standardize_locale("in_ID") == "id_ID");
    CHECK(l10n::standardize_locale("en_UK") == "en_GB");
    CHECK(l10n::standardize_locale("C") == "en");

    CHECK(l10n::compare_locales("fr", "fr") == 10);
    CHECK(l10n::compare_locales("es", "es_MX") == 5);
    CHECK(l10n::compare_locales("es_MX", "es_AR") == 4);
    CHECK(l10n::compare_locales("es_MX", "es_MX") == 10);
    CHECK(l10n::compare_locales("fr", "de") == 0);
    CHECK(l10n::compare_locales("zh_TW", "zh_Hant_TW") == 10);
    CHECK(l10n::compare_locales("zh_TW", "zh_CN") < l10n::compare_locales("zh_TW", "zh_Hant"));

    CHECK(l10n::is_locale("fr"));
    CHECK(l10n::is_locale("fil_PH"));
    CHECK_FALSE(l10n::is_locale("french"));
    CHECK_FALSE(l10n::is_locale("f"));
    CHECK_FALSE(l10n::is_locale("zz!"));

    CHECK(l10n::is_locale_right_to_left("ar"));
    CHECK(l10n::is_locale_right_to_left("he_IL"));
    CHECK(l10n::is_locale_right_to_left("fa"));
    CHECK_FALSE(l10n::is_locale_right_to_left("en"));
    CHECK_FALSE(l10n::is_locale_right_to_left("ja"));
}

TEST_CASE("plural rules pick forms as gettext's do") {
    auto polish = l10n::PluralRules::parse(l10n::plural_rules_for("pl"));
    REQUIRE_MESSAGE(polish.ok(), polish.error().message);
    CHECK(polish.value().nplurals() == 3);
    const std::vector<std::pair<int, int>> polish_forms{{1, 0},  {2, 1},  {4, 1},   {5, 2}, {12, 2},
                                                        {22, 1}, {25, 2}, {112, 2}, {0, 2}};
    for (const auto& [n, form] : polish_forms) {
        CHECK_MESSAGE(polish.value().evaluate(n) == form, n);
    }
    auto english = l10n::PluralRules::parse(l10n::plural_rules_for("en_US"));
    REQUIRE(english.ok());
    CHECK(english.value().nplurals() == 2);
    CHECK(english.value().evaluate(1) == 0);
    CHECK(english.value().evaluate(0) == 1);
    auto arabic = l10n::PluralRules::parse(l10n::plural_rules_for("ar"));
    REQUIRE(arabic.ok());
    CHECK(arabic.value().nplurals() == 6);
    CHECK(arabic.value().evaluate(0) == 0);
    CHECK(arabic.value().evaluate(1) == 1);
    CHECK(arabic.value().evaluate(2) == 2);
    CHECK(arabic.value().evaluate(5) == 3);
    CHECK(arabic.value().evaluate(11) == 4);
    CHECK(arabic.value().evaluate(100) == 5);
    auto japanese = l10n::PluralRules::parse(l10n::plural_rules_for("ja"));
    REQUIRE(japanese.ok());
    CHECK(japanese.value().nplurals() == 1);
    CHECK(japanese.value().evaluate(7) == 0);

    CHECK_FALSE(l10n::PluralRules::parse("plural=n != 1;").ok());
    CHECK_FALSE(l10n::PluralRules::parse("nplurals=x; plural=n != 1;").ok());
}

TEST_CASE("translations find messages by context and pick plural forms") {
    l10n::Translation polish;
    polish.set_locale("pl-PL");
    CHECK(polish.locale() == "pl_PL");
    polish.add_message("Open", "Otwórz", "door");
    polish.add_message("Open", "Otwarte", "shop");
    polish.add_plural_message("%d coin", {"%d moneta", "%d monety", "%d monet"});
    REQUIRE(polish.message("Open", "door") != nullptr);
    CHECK(*polish.message("Open", "door") == "Otwórz");
    CHECK(*polish.message("Open", "shop") == "Otwarte");
    CHECK(polish.message("Open") == nullptr);
    CHECK(*polish.plural_message("%d coin", 1) == "%d moneta");
    CHECK(*polish.plural_message("%d coin", 3) == "%d monety");
    CHECK(*polish.plural_message("%d coin", 5) == "%d monet");
    CHECK(polish.plural_message("%d coin", -1) == nullptr);
    CHECK(*polish.message("%d coin") == "%d moneta");

    polish.set_plural_rules_override("nplurals=2; plural=(n != 1);");
    CHECK(polish.plural_rules().nplurals() == 2);
    CHECK(*polish.plural_message("%d coin", 5) == "%d monety");
}

TEST_CASE("gettext .po and .mo files read as TranslationLoaderPO reads them") {
    const std::string po = R"(# A comment
msgid ""
msgstr ""
"Language: pl\n"
"Plural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2);\n"

msgid "Quit"
msgstr "Wyjdź"

#, fuzzy
msgid "Options"
msgstr "Opcje"

msgctxt "door"
msgid "Open"
msgstr ""
"Otw"
"órz"

msgid "Untranslated"
msgstr ""

msgid "Line\nbreak \"quoted\""
msgstr "Wiersz\nłamany \"cytat\""

msgid "%d coin"
msgid_plural "%d coins"
msgstr[0] "%d moneta"
msgstr[1] "%d monety"
msgstr[2] "%d monet"
)";
    auto read = l10n::read_po(po);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    REQUIRE(read.value().translations.size() == 1);
    const l10n::Translation& polish = read.value().translations[0];
    CHECK(polish.locale() == "pl");
    CHECK(polish.plural_rules_override().find("nplurals=3;") != std::string::npos);
    CHECK(*polish.message("Quit") == "Wyjdź");
    CHECK(polish.message("Options") == nullptr);
    CHECK(*polish.message("Open", "door") == "Otwórz");
    REQUIRE(polish.message("Untranslated") != nullptr);
    CHECK(polish.message("Untranslated")->empty());
    CHECK(*polish.message("Line\nbreak \"quoted\"") == "Wiersz\nłamany \"cytat\"");
    CHECK(*polish.plural_message("%d coin", 22) == "%d monety");

    auto bad = l10n::read_po("msgid \"a\"\nmsgid \"b\"\nmsgstr \"c\"\n");
    REQUIRE_FALSE(bad.ok());
    CHECK(bad.error().message.starts_with("line 2:"));
    CHECK_FALSE(l10n::read_po("msgid \"a\nmsgstr \"b\"\n").ok());

    const std::string mo = mo_file({
        {"", "Language: pl\nPlural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && "
             "(n%100<10 || n%100>=20) ? 1 : 2);\n"},
        {"%d coin" + std::string(1, '\0') + "%d coins",
         "%d moneta" + std::string(1, '\0') + "%d monety" + std::string(1, '\0') + "%d monet"},
        {"Quit", "Wyjdź"},
        {"door\x04Open", "Otwórz"},
    });
    auto compiled = l10n::read_mo(mo);
    REQUIRE_MESSAGE(compiled.ok(), compiled.error().message);
    REQUIRE(compiled.value().translations.size() == 1);
    const l10n::Translation& from_mo = compiled.value().translations[0];
    CHECK(from_mo.locale() == "pl");
    CHECK(*from_mo.message("Quit") == "Wyjdź");
    CHECK(*from_mo.message("Open", "door") == "Otwórz");
    CHECK(*from_mo.plural_message("%d coin", 12) == "%d monet");
    CHECK_FALSE(l10n::read_mo("not a mo file at all, though long enough").ok());
    CHECK_FALSE(l10n::read_mo(mo.substr(0, 40)).ok());

    auto by_name = l10n::read_translation_file("lang/pl.mo", mo);
    REQUIRE(by_name.ok());
    CHECK(by_name.value().translations[0].messages().size() == 3);
}

TEST_CASE("CSV files read as translations") {
    const std::string csv = "keys,?context,fr,_notes,es_MX,?plural\n"
                            "Play,,Jouer,the title button,Jugar,\n"
                            "Open,door,Ouvrir,,Abrir,\n"
                            "Open,shop,Ouvert,,Abierto,\n"
                            "\"Say \"\"hi\"\"\",,\"Dis \"\"salut\"\"\",,Di\\thola,\n"
                            "Two\\nlines,,\"Deux\nlignes\",,Dos\\nlíneas,\n"
                            "%d apple,,%d pomme,,%d manzana,%d apples\n"
                            ",,%d pommes,,%d manzanas,\n"
                            "?pluralrule,,nplurals=2; plural=(n > 1);,,,\n";
    auto read = l10n::read_csv(csv);
    REQUIRE_MESSAGE(read.ok(), read.error().message);
    CHECK(read.value().problems.empty());
    REQUIRE(read.value().translations.size() == 2);
    const l10n::Translation& french = read.value().translations[0];
    const l10n::Translation& spanish = read.value().translations[1];
    CHECK(french.locale() == "fr");
    CHECK(spanish.locale() == "es_MX");
    CHECK(*french.message("Play") == "Jouer");
    CHECK(*french.message("Open", "door") == "Ouvrir");
    CHECK(*spanish.message("Open", "shop") == "Abierto");
    CHECK(*french.message("Say \"hi\"") == "Dis \"salut\"");
    CHECK(*spanish.message("Say \"hi\"") == "Di\thola");
    CHECK(*french.message("Two\\nlines") == "Deux\nlignes");
    CHECK(*spanish.message("Two\\nlines") == "Dos\nlíneas");
    CHECK(french.plural_rules_override() == "nplurals=2; plural=(n > 1);");
    CHECK(*french.plural_message("%d apple", 0) == "%d pomme");
    CHECK(*french.plural_message("%d apple", 2) == "%d pommes");
    CHECK(*spanish.plural_message("%d apple", 0) == "%d manzanas");

    auto keys =
        l10n::read_csv("keys;fr\nTwo\\nlines;Deux\\nlignes\n",
                       {.delimiter = ';', .unescape_keys = true, .unescape_translations = false});
    REQUIRE(keys.ok());
    CHECK(*keys.value().translations[0].message("Two\nlines") == "Deux\\nlignes");

    auto unnamed = l10n::read_csv("keys,fr,french\nA,B,C\n");
    REQUIRE(unnamed.ok());
    CHECK(unnamed.value().translations.size() == 1);
    REQUIRE(unnamed.value().problems.size() == 1);
    CHECK(unnamed.value().problems[0].line == 1);
    auto none = l10n::read_csv("keys\nA\n");
    REQUIRE(none.ok());
    CHECK(none.value().translations.empty());
    CHECK(none.value().problems.size() == 1);
}

TEST_CASE("placeholders are read by sprintf and format") {
    const l10n::Placeholders found = l10n::placeholders_of("%d%% of %-5.2f by {name} {0} {} %q");
    CHECK(found.conversions == std::vector<std::string>{"%d", "%f"});
    CHECK(found.names == std::set<std::string>{"{name}", "{0}"});
    CHECK(l10n::placeholder_problem("%d of %s", "%d sur %s").empty());
    CHECK(l10n::placeholder_problem("%d of %s", "%s sur %d") ==
          "has %s %d where the source has %d %s");
    CHECK(l10n::placeholder_problem("Hi", "Salut %s") == "has %s where the source has none");
    CHECK(l10n::placeholder_problem("Hi {name}", "Salut").empty());
}

TEST_CASE("pseudolocalization makes text") {
    l10n::Pseudolocalization settings;
    CHECK(l10n::pseudolocalize(settings, "Start") == "[Ŝŧáŕŧ]");
    CHECK(l10n::pseudolocalize(settings, "%d left") == "[%d łéf́ŧ]");
    settings.skip_placeholders = false;
    CHECK(l10n::pseudolocalize(settings, "%d") == "[%d́]");
    settings = {};
    settings.replace_with_accents = false;
    settings.double_vowels = true;
    CHECK(l10n::pseudolocalize(settings, "Start game") == "[Staart gaamee]");
    settings.double_vowels = false;
    settings.expansion_ratio = 0.4;
    CHECK(l10n::pseudolocalize(settings, "Start game") == "[__Start game__]");
    settings.expansion_ratio = 0.0;
    settings.override = true;
    CHECK(l10n::pseudolocalize(settings, "Hi %s") == "[***%s]");
    settings.override = false;
    settings.fake_bidi = true;
    settings.prefix = "";
    settings.suffix = "";
    const std::string bidi = l10n::pseudolocalize(settings, "ab");
    CHECK(bidi.starts_with("\xE2\x80\xAE"));
    CHECK(bidi.ends_with("\xE2\x80\xAC"));
}

TEST_CASE("controls show their text translated in the game's locale") {
    Project project("controls", R"({"translations": ["menu.csv"]})",
                    {{"menu.csv", std::string(kMenuCsv)}},
                    R"({
        "menu": {"components": {"StackBox": {"vertical": true},
            "Widget": {"anchor_right": 1.0, "anchor_bottom": 1.0,
                        "children": ["play", "quit", "box", "level", "hint"]}}},
        "play": {"components": {"Widget": {}, "Button": {"text": "Play"}}},
        "quit": {"components": {"Widget": {"auto_translate_mode": "disabled"},
                                "Button": {"text": "Quit"}}},
        "box": {"components": {"Widget": {"auto_translate_mode": "disabled",
                                           "children": ["inner", "always"]},
                               "StackBox": {"vertical": true}}},
        "inner": {"components": {"Widget": {}, "Label": {"text": "Play"}}},
        "always": {"components": {"Widget": {"auto_translate_mode": "always"},
                                  "Label": {"text": "Play"}}},
        "level": {"components": {"Widget": {}, "Dropdown": {"items": [
            {"text": "Easy"}, {"text": "Hard", "auto_translate_mode": "disabled"}],
            "selected": 0}}},
        "hint": {"components": {"Widget": {"tooltip_text": "Hint"},
                                "TextField": {"placeholder_text": "Play"}}}
    })");
    const std::string ids = R"(["play", "quit", "inner", "always", "level"])";
    CHECK(project.shown(ids) == "play: Play; quit: Quit; inner: Play; always: Play; level: Easy");

    world::World& world = project.world();
    CHECK(l10n::locale(world) == "en");
    CHECK(l10n::tr(world, "Play") == "Play");
    l10n::set_locale(world, "fr_BE");
    CHECK(l10n::locale(world) == "fr_BE");
    CHECK(l10n::tr(world, "Play") == "Jouer");
    CHECK(l10n::tr(world, "Credits") == "Credits");
    CHECK(project.shown(ids) ==
          "play: Jouer; quit: Quit; inner: Play; always: Jouer; level: Facile");
    REQUIRE(project.call("ui.popup", R"({"id": "level"})").ok);
    command::Reply layout = project.call("ui.layout", R"({"ids": ["level"]})");
    REQUIRE(layout.ok);
    const json::Value& items = *layout.value.find("popups")->as_array()[0].find("items");
    CHECK(items.as_array()[0].find("text")->as_string() == "Facile");
    CHECK(items.as_array()[1].find("text")->as_string() == "Hard");
    REQUIRE(project.call("ui.popup", R"({"id": "level", "open": false})").ok);

    REQUIRE(project.call("ui.tooltip", R"({"id": "hint"})").ok);
    layout = project.call("ui.layout", R"({"ids": ["hint"]})");
    REQUIRE(layout.ok);
    CHECK(layout.value.find("tooltip")->find("text")->as_string() == "Astuce");

    l10n::set_locale(world, "ar");
    CHECK(project.shown(R"(["play", "quit"])") == "play: العب (rtl); quit: Quit");
    CHECK(l10n::text_language(world) == "ar");
}

TEST_CASE("the locale comes from the project, the player and the fallback") {
    Project tested("tested", R"({"translations": ["menu.csv"], "test": "fr"})",
                   {{"menu.csv", std::string(kMenuCsv)}},
                   R"({"play": {"components": {"Widget": {}, "Label": {"text": "Play"}}}})");
    CHECK(l10n::locale(tested.world()) == "fr");
    CHECK(tested.shown(R"(["play"])") == "play: Jouer");

    world::ComponentRegistry components;
    world::World world{components};
    slash::asset::Assets assets{{.read = [](std::string_view) -> slash::Result<std::string> {
                                     return slash::make_error(slash::ErrorCode::NotFound, "none");
                                 },
                                 .stamp = {}}};
    l10n::Settings settings;
    l10n::install(world, assets, settings, "de-AT");
    CHECK(l10n::locale(world) == "de_AT");
    CHECK(l10n::system_locale(world) == "de_AT");
    CHECK(l10n::text_language(world).empty());
    l10n::set_locale(world, "it");
    l10n::install(world, assets, settings, "en");
    CHECK(l10n::locale(world) == "it");
    settings.test = "ja";
    l10n::install(world, assets, settings, "en");
    CHECK(l10n::locale(world) == "ja");
    CHECK(l10n::text_language(world) == "ja");
    world::World bare{components};
    CHECK(l10n::tr(bare, "Play") == "Play");
    CHECK(l10n::tr_n(bare, "%d coin", "%d coins", 2) == "%d coins");
    CHECK(l10n::locale(bare) == "en");
}

TEST_CASE("lookups take the best locale, then the fallback, then the source") {
    const std::string spanish = "keys,es,es_AR\nCar,Coche,Auto\nBus,Autobús,\n";
    const std::string english = "keys,en\nCar,Automobile\nTruck,Lorry\n";
    const std::string japanese = "keys,en\nはじめる,Start\n";
    Project project("fallback",
                    R"({"translations": ["es.csv", "en.csv", "ja.csv"], "fallback": "en"})",
                    {{"es.csv", spanish}, {"en.csv", english}, {"ja.csv", japanese}}, "{}");
    world::World& world = project.world();
    CHECK(compact(json::Value(json::Array{"es", "es_AR", "en"})) ==
          compact(*project.call("l10n.state", "{}").value.find("locales")));
    l10n::set_locale(world, "es_MX");
    CHECK(l10n::tr(world, "Car") == "Coche");
    l10n::set_locale(world, "es_AR");
    CHECK(l10n::tr(world, "Car") == "Auto");
    CHECK(l10n::tr(world, "Bus") == "Autobús");
    CHECK(l10n::tr(world, "Truck") == "Lorry");
    l10n::set_locale(world, "ja");
    CHECK(l10n::tr(world, "はじめる") == "Start");
    l10n::set_locale(world, "en_GB");
    CHECK(l10n::tr(world, "Car") == "Automobile");
}

TEST_CASE("plural lookups and pseudolocalization in a session") {
    const std::string po = "msgid \"\"\nmsgstr \"Language: pl\\n\"\n"
                           "\"Plural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && "
                           "(n%100<10 || n%100>=20) ? 1 : 2);\\n\"\n\n"
                           "msgid \"%d coin\"\nmsgid_plural \"%d coins\"\n"
                           "msgstr[0] \"%d moneta\"\nmsgstr[1] \"%d monety\"\n"
                           "msgstr[2] \"%d monet\"\n";
    Project project("plurals",
                    R"({"translations": ["pl.po"], "test": "pl",
                        "pseudo": {"enabled": true}})",
                    {{"pl.po", po}},
                    R"({"title": {"components": {"Widget": {}, "Label": {"text": "Start"}}}})");
    world::World& world = project.world();
    const l10n::Pseudolocalization pseudo{};
    CHECK(l10n::tr_n(world, "%d coin", "%d coins", 1) == l10n::pseudolocalize(pseudo, "%d moneta"));
    CHECK(l10n::tr_n(world, "%d coin", "%d coins", 14) == l10n::pseudolocalize(pseudo, "%d monet"));
    CHECK(l10n::tr_n(world, "%d cat", "%d cats", 1) == l10n::pseudolocalize(pseudo, "%d cat"));
    CHECK(l10n::tr_n(world, "%d cat", "%d cats", 2) == l10n::pseudolocalize(pseudo, "%d cats"));
    CHECK(l10n::tr(world, "Start") == "[Ŝŧáŕŧ]");
    CHECK(project.shown(R"(["title"])") == "title: [Ŝŧáŕŧ]");
    command::Reply reply = project.call(
        "l10n.state", R"({"tr": [{"message": "%d coin", "plural": "%d coins", "n": 3}, "Start"]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(compact(*reply.value.find("tr")) ==
          compact(json::Value(json::Array{l10n::pseudolocalize(pseudo, "%d monety"), "[Ŝŧáŕŧ]"})));
    CHECK(reply.value.find("pseudolocalization")->as_bool());
}

TEST_CASE("layout direction follows the root and forced settings") {
    const std::string scene = R"({
        "root": {"components": {"Widget": {"children": ["ltr", "inherits"]}, "StackBox": {}}},
        "ltr": {"components": {"Widget": {"layout_direction": "ltr"}, "Label": {"text": "A"}}},
        "inherits": {"components": {"Widget": {}, "Label": {"text": "B"}}}
    })";
    const auto first_on_right = [](Project& project) {
        command::Reply reply = project.call("ui.layout", R"({"ids": ["ltr", "inherits"]})");
        REQUIRE_MESSAGE(reply.ok, reply.message);
        const json::Array& controls = reply.value.find("controls")->as_array();
        return controls[0].find("rect")->as_array()[0].as_double() >
               controls[1].find("rect")->as_array()[0].as_double();
    };
    Project rtl("rtl", R"({"layout_direction": "rtl"})", {}, scene);
    CHECK(first_on_right(rtl));
    CHECK(l10n::is_layout_rtl(rtl.world(), "inherited", nullptr));
    CHECK_FALSE(l10n::is_layout_rtl(rtl.world(), "ltr", nullptr));
    Project forced("forced", R"({"force_right_to_left": true})", {}, scene);
    CHECK(first_on_right(forced));
    CHECK(l10n::is_layout_rtl(forced.world(), "application_locale", nullptr));
    CHECK_FALSE(l10n::is_layout_rtl(forced.world(), "ltr", nullptr));
    Project normal("normal", "{}", {}, scene);
    CHECK_FALSE(first_on_right(normal));
    world::World& world = normal.world();
    CHECK_FALSE(l10n::is_layout_rtl(world, "system_locale", nullptr));
    l10n::set_locale(world, "he");
    CHECK(l10n::is_layout_rtl(world, "application_locale", nullptr));
    CHECK_FALSE(l10n::is_layout_rtl(world, "system_locale", nullptr));
    const bool parent = false;
    CHECK_FALSE(l10n::is_layout_rtl(world, "inherited", &parent));
    CHECK(l10n::is_layout_rtl(world, "rtl", &parent));
}

TEST_CASE("localization settings validate and translation files report problems") {
    auto errors = l10n::validate_settings(
        parse(R"({"fallback": 3, "layout_direction": "rtl_please"})"), "/localization");
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].path == "/localization/fallback");
    CHECK(errors[1].path == "/localization/layout_direction");
    errors = l10n::validate_settings(
        parse(R"({"translations": ["menu.txt", "../out.csv", "ok.mo"]})"), "/i");
    REQUIRE(errors.size() == 2);
    CHECK(errors[0].path == "/i/translations/0");
    CHECK(errors[1].path == "/i/translations/1");
    const l10n::Settings parsed =
        l10n::parse_settings(parse(R"({"translations": ["a.po"], "fallback": "de", "test": "fr",
                  "pseudo": {"enabled": true, "expansion_ratio": 0.3},
                  "layout_direction": "system_locale"})"));
    CHECK(parsed.translations == std::vector<std::string>{"a.po"});
    CHECK(parsed.fallback == "de");
    CHECK(parsed.test == "fr");
    CHECK(parsed.pseudolocalization.use_pseudolocalization);
    CHECK(parsed.pseudolocalization.expansion_ratio == doctest::Approx(0.3));
    CHECK(parsed.root_node_layout_direction == l10n::RootDirection::SystemLocale);

    Project project("problems", R"({"translations": ["bad.csv", "gone.po"]})",
                    {{"bad.csv", "keys,fr,french\nA,B,C\n"}}, "{}");
    command::Reply reply = project.call("l10n.state", "{}");
    REQUIRE(reply.ok);
    const json::Value& problems = *reply.value.find("problems");
    REQUIRE(problems.as_array().size() == 2);
    CHECK(problems.as_array()[0].find("file")->as_string() == "bad.csv");
    CHECK(problems.as_array()[0].find("line")->as_int() == 1);
    CHECK(problems.as_array()[1].find("file")->as_string() == "gone.po");
}

TEST_CASE("l10n.set_locale switches the game's language") {
    Project project("set", R"({"translations": ["menu.csv"]})",
                    {{"menu.csv", std::string(kMenuCsv)}},
                    R"({"play": {"components": {"Widget": {}, "Label": {"text": "Play"}}}})");
    REQUIRE(project.call("events.subscribe", R"({"kinds": ["translation_changed"]})").ok);
    command::Reply reply = project.call("l10n.set_locale", R"({"locale": "fr-CA"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(compact(reply.value) == R"({"locale":"fr_CA","was":"en"})");
    CHECK(project.shown(R"(["play"])") == "play: Jouer");
    reply = project.call("l10n.set_locale", R"({"locale": "fr_CA"})");
    CHECK(compact(reply.value) == R"({"locale":"fr_CA"})");
    reply = project.call("l10n.set_locale", R"({"locale": "de"})");
    REQUIRE(reply.ok);
    CHECK(reply.value.find("warning") != nullptr);
    reply = project.call("l10n.set_locale", R"({"locale": "german"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.code == command::code::kInvalidParams);
    CHECK(reply.data.find("path")->as_string() == "/locale");
    REQUIRE(project.call("step", "{}").ok);
    reply = project.call("events.read", R"({"subscription": "events_1"})");
    REQUIRE(reply.ok);
    CHECK(reply.value.find("events")->as_array().size() == 2);
}

TEST_CASE("l10n.extract collects messages into a POT file") {
    constexpr std::string_view kPo =
        "msgid \"\"\n"
        "msgstr \"\"\n"
        "\"Plural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && "
        "(n%100<10 || n%100>=20) ? 1 : 2);\\n\"\n"
        "\n"
        "msgid \"Play\"\n"
        "msgstr \"Graj\"\n";
    Project project(
        "extract", R"({"translations": ["menu.csv", "pl.po"]})",
        {{"menu.csv", "keys,fr\nPlay,Jouer\n"},
         {"pl.po", std::string(kPo)},
         {"hud.prefab.json",
          R"({"format": 1, "components": {"Widget": {"tooltip_text": "Health"},
                                            "Label": {"text": "HP"}}})"},
         {"src/hud.cpp", "#include \"slash/l10n/l10n.hpp\"\n"
                         "void hud(slash::world::World& world, int coins) {\n"
                         "    show(slash::l10n::tr(world, \"Paused\"));\n"
                         "    show(slash::l10n::tr(world, \"Open\", \"door\"));\n"
                         "    show(slash::l10n::tr_n(world, \"%d coin\", \"%d coins\", coins));\n"
                         "    show(slash::l10n::tr(world, name));\n"
                         "}\n"}},
        R"({"menu": {"components": {"Widget": {"children": ["play", "name"]}}},
            "play": {"components": {"Widget": {"tooltip_text": "Start a new game"},
                                    "Button": {"text": "Play"}}},
            "name": {"components": {"Widget": {"auto_translate_mode": "disabled"},
                                    "Label": {"text": "Mira"},
                                    "TextField": {"placeholder_text": "Your name"}}},
            "difficulty": {"components": {"Widget": {}, "Dropdown": {"items": [
                {"text": "Easy"}, {"text": "Hard", "auto_translate_mode": "disabled"}]}}}})");
    project.write("project.json", R"({"format": 1, "name": "Menu",
        "main_scene": "main.scene.json", "gameplay": {"sources": ["src"]},
        "localization": {"translations": ["menu.csv", "pl.po"]}})");

    command::Reply reply = project.call("l10n.extract", R"({"list": true})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    std::vector<std::string> found;
    for (const json::Value& item : reply.value.find("list")->as_array()) {
        found.push_back(compact(item));
    }
    CHECK(found == std::vector<std::string>{
                       R"({"message":"HP","where":["hud.prefab.json"]})",
                       R"({"message":"Health","where":["hud.prefab.json"]})",
                       R"({"message":"Easy","where":["main.scene.json"]})",
                       R"({"message":"Play","where":["main.scene.json"]})",
                       R"({"message":"Start a new game","where":["main.scene.json"]})",
                       R"({"message":"Paused","where":["src/hud.cpp:3"]})",
                       R"({"context":"door","message":"Open","where":["src/hud.cpp:4"]})",
                       R"({"message":"%d coin","plural":"%d coins","where":["src/hud.cpp:5"]})",
                   });
    CHECK(reply.value.find("messages")->as_int() == 8);

    reply = project.call("l10n.extract", R"({"pot": "menu.pot"})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    auto pot = slash::platform::read_file((project.root / "menu.pot").string());
    REQUIRE(pot.ok());
    CHECK(pot.value().starts_with("# LANGUAGE translation for Menu for the following files:\n"
                                  "# hud.prefab.json\n# main.scene.json\n# src/hud.cpp\n"));
    CHECK(pot.value().find("\n#: src/hud.cpp:4\nmsgctxt \"door\"\nmsgid \"Open\"\nmsgstr \"\"\n") !=
          std::string::npos);
    CHECK(pot.value().find("#: src/hud.cpp:5\nmsgid \"%d coin\"\nmsgid_plural \"%d coins\"\n"
                           "msgstr[0] \"\"\nmsgstr[1] \"\"\n") != std::string::npos);
    reply = project.call("l10n.extract", R"({"pot": "menu.pot"})");
    REQUIRE(reply.ok);
    CHECK(project.call("undo", "{}").ok);
    CHECK_FALSE(std::filesystem::exists(project.root / "menu.pot"));

    reply = project.call("l10n.extract", R"({"add_to": ["menu.csv", "pl.po"]})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(compact(*reply.value.find("added")) ==
          R"({"menu.csv":{"added":5,"skipped":2},"pl.po":{"added":7}})");
    auto csv = slash::platform::read_file((project.root / "menu.csv").string());
    REQUIRE(csv.ok());
    CHECK(csv.value() == "keys,fr\nPlay,Jouer\nHP,\nHealth,\nEasy,\nStart a new game,\nPaused,\n");
    auto po = slash::platform::read_file((project.root / "pl.po").string());
    REQUIRE(po.ok());
    CHECK(po.value().ends_with("\nmsgid \"%d coin\"\nmsgid_plural \"%d coins\"\n"
                               "msgstr[0] \"\"\nmsgstr[1] \"\"\nmsgstr[2] \"\"\n"));
    reply = project.call("l10n.extract", R"({"add_to": ["pl.po"]})");
    REQUIRE(reply.ok);
    CHECK(compact(*reply.value.find("added")) == R"({"pl.po":{"added":0}})");
    CHECK(project.call("undo", "{}").ok);
    csv = slash::platform::read_file((project.root / "menu.csv").string());
    CHECK(csv.value() == "keys,fr\nPlay,Jouer\n");

    reply = project.call("l10n.extract", R"({"add_to": ["menu.cvs"]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data.find("path")->as_string() == "/add_to/0");
    CHECK(reply.message.find("did you mean \"menu.csv\"") != std::string::npos);
    reply = project.call("l10n.extract", R"({"pot": "menu.po"})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data.find("path")->as_string() == "/pot");
}

TEST_CASE("l10n.check finds placeholders, missing messages and text that doesn't fit") {
    Project project(
        "check", R"({"translations": ["menu.csv"]})",
        {{"menu.csv", "keys,fr,de\n"
                      "Play,Jouer à ce jeu maintenant,Spielen\n"
                      "%d of %s,%s sur %d,%d von %s\n"
                      "Hi {name},Salut {nom},Hallo {name}\n"
                      "Gone,Parti,Weg\n"
                      "Quit,Quitter,\n"}},
        R"({"play": {"components": {"Widget": {"offset_right": 60.0, "offset_bottom": 30.0},
                                    "Label": {"text": "Play", "clip_text": true}}},
            "quit": {"components": {"Widget": {"offset_top": 40.0}, "Label": {"text": "Quit"}}},
            "hint": {"components": {"Widget": {"offset_top": 80.0},
                                    "Label": {"text": "Hint"}}}})");
    project.write("src/hud.cpp", "void hud(World& world) {\n"
                                 "    show(tr(world, \"%d of %s\"));\n"
                                 "    show(tr(world, \"Hi {name}\"));\n"
                                 "}\n");
    project.write("project.json", R"({"format": 1, "name": "Menu",
        "main_scene": "main.scene.json", "gameplay": {"sources": ["src"]},
        "ui": {"system_font_fallback": false},
        "localization": {"translations": ["menu.csv"]}})");

    command::Reply reply = project.call("l10n.check", "{}");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    std::vector<std::string> errors;
    for (const json::Value& error : reply.value.find("errors")->as_array()) {
        errors.push_back(error.find("check")->as_string() + " " +
                         error.find("locale")->as_string() + ": " +
                         error.find("message")->as_string());
    }
    CHECK(errors == std::vector<std::string>{
                        R"(placeholders fr: "%d of %s" has %s %d where the source has %d %s)",
                        R"(placeholders fr: "Hi {name}" has {nom}, which the source doesn't)",
                        R"(overflow fr: "Jouer à ce jeu maintenant" doesn't fit its control )"
                        R"(in fr; "Play" does)",
                    });
    const json::Value& overflow = reply.value.find("errors")->as_array()[2];
    CHECK(overflow.find("file")->as_string() == "main.scene.json");
    CHECK(overflow.find("path")->as_string() == "/entities/play");
    std::vector<std::string> warnings;
    for (const json::Value& warning : reply.value.find("warnings")->as_array()) {
        warnings.push_back(warning.find("check")->as_string() + " " +
                           warning.find("locale")->as_string() + ": " +
                           warning.find("message")->as_string());
    }
    CHECK(warnings == std::vector<std::string>{
                          R"(missing fr: "Hint" has no translation)",
                          R"(stale fr: "Gone" is translated but no scene or tr call shows it)",
                          R"(missing de: "Hint" has no translation)",
                          R"(missing de: "Quit" has no translation)",
                          R"(stale de: "Gone" is translated but no scene or tr call shows it)",
                      });
    CHECK(compact(*reply.value.find("checked")) ==
          R"({"locales":["fr","de"],"messages":5,"scenes":1})");

    reply = project.call("l10n.check", R"({"locales": ["de"], "max": 1})");
    REQUIRE(reply.ok);
    CHECK(reply.value.find("errors") == nullptr);
    CHECK(reply.value.find("warnings")->as_array().size() == 1);
    CHECK(reply.value.find("warnings_more")->as_int() == 2);
    reply = project.call("l10n.check", R"({"locales": ["es"]})");
    REQUIRE_FALSE(reply.ok);
    CHECK(reply.data.find("path")->as_string() == "/locales/0");

    project.write("project.json", R"({"format": 1, "name": "Menu",
        "main_scene": "main.scene.json", "gameplay": {"sources": ["src"]},
        "ui": {"system_font_fallback": false},
        "localization": {"translations": ["menu.csv"], "pseudo": {"expansion_ratio": 1.0}}})");
    reply = project.call("l10n.check", R"({"locales": ["de"], "pseudolocalization": true})");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    REQUIRE(reply.value.find("errors") != nullptr);
    const json::Array& pseudo = reply.value.find("errors")->as_array();
    REQUIRE(pseudo.size() == 1);
    CHECK(pseudo[0].find("id")->as_string() == "play");
    CHECK(pseudo[0].find("locale") == nullptr);
    CHECK(pseudo[0].find("message")->as_string().find("pseudolocalized") != std::string::npos);

    reply = project.call("test.run", "{}");
    REQUIRE_MESSAGE(reply.ok, reply.message);
    CHECK(reply.value.find("failed")->as_array().size() == 3);
}

TEST_CASE("an untranslated .po message falls back to the next locale and then the source text") {
    const std::string po = "msgid \"\"\nmsgstr \"Language: pl\\n\"\n"
                           "\"Plural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && "
                           "(n%100<10 || n%100>=20) ? 1 : 2);\\n\"\n\n"
                           "msgid \"Quit\"\nmsgstr \"\"\n\n"
                           "msgid \"Play\"\nmsgstr \"\"\n\n"
                           "msgid \"%d coin\"\nmsgid_plural \"%d coins\"\n"
                           "msgstr[0] \"\"\nmsgstr[1] \"\"\nmsgstr[2] \"\"\n";
    Project project("untranslated",
                    R"({"translations": ["pl.po", "en.csv"], "test": "pl", "fallback": "en"})",
                    {{"pl.po", po}, {"en.csv", "keys,en\nPlay,Start\n"}}, "{}");
    world::World& world = project.world();
    CHECK(l10n::tr(world, "Quit") == "Quit");
    CHECK(l10n::tr(world, "Play") == "Start");
    CHECK(l10n::tr_n(world, "%d coin", "%d coins", 2) == "%d coins");
    CHECK(l10n::tr_n(world, "%d coin", "%d coins", 1) == "%d coin");
}

TEST_CASE(".mo files whose offsets point past the end are refused") {
    std::string mo = mo_file(
        {{"", "Language: pl\nPlural-Forms: nplurals=2; plural=(n!=1);\n"}, {"Quit", "Wyjdź"}});
    REQUIRE(l10n::read_mo(mo).ok());
    std::string far = mo;
    far.replace(28, 8, std::string());
    std::string entry;
    put32(entry, 0x20);
    put32(entry, 0xFFFFFFF0U);
    far.insert(28, entry);
    CHECK_FALSE(l10n::read_mo(far).ok());
    std::string table = mo;
    table.replace(12, 4, std::string());
    std::string at;
    put32(at, static_cast<std::uint32_t>(table.size() - 4));
    table.insert(12, at);
    CHECK_FALSE(l10n::read_mo(table).ok());
}

TEST_CASE("tr_n applies pseudolocalization when enabled") {
    world::ComponentRegistry components;
    world::World world{components};
    slash::asset::Assets assets{{.read = [](std::string_view) -> slash::Result<std::string> {
                                     return slash::make_error(slash::ErrorCode::NotFound, "none");
                                 },
                                 .stamp = {}}};
    l10n::Settings settings;
    settings.pseudolocalization.use_pseudolocalization = true;
    settings.pseudolocalization.prefix = "[";
    settings.pseudolocalization.suffix = "]";
    l10n::install(world, assets, settings, "en");
    const std::string one = l10n::tr_n(world, "%d coin", "%d coins", 1);
    const std::string many = l10n::tr_n(world, "%d coin", "%d coins", 2);
    CHECK(one.starts_with('['));
    CHECK(one.ends_with(']'));
    CHECK(many.starts_with('['));
    CHECK(many.ends_with(']'));
}

TEST_CASE("Cornish plural rules parse and select all six forms") {
    auto kw = l10n::PluralRules::parse(l10n::plural_rules_for("kw"));
    REQUIRE_MESSAGE(kw.ok(), kw.error().message);
    CHECK(kw.value().nplurals() == 6);
    const std::vector<std::pair<int, int>> forms{{0, 0}, {1, 1},  {2, 2}, {1000, 2},
                                                 {3, 3}, {21, 4}, {4, 5}};
    for (const auto& [n, form] : forms) {
        CHECK_MESSAGE(kw.value().evaluate(n) == form, n);
    }
}

TEST_CASE("plural rules handle nested parentheses") {
    auto nested = l10n::PluralRules::parse("nplurals=3; plural=(n>0 ? ((n%10==1) ? 1 : 2) : 0);");
    REQUIRE_MESSAGE(nested.ok(), nested.error().message);
    CHECK(nested.value().nplurals() == 3);
    const std::vector<std::pair<int, int>> forms{{0, 0}, {1, 1}, {2, 2}, {11, 1}, {12, 2}};
    for (const auto& [n, form] : forms) {
        CHECK_MESSAGE(nested.value().evaluate(n) == form, n);
    }
}

TEST_CASE("is_locale_right_to_left recognizes RTL and LTR script tags") {
    CHECK(l10n::is_locale_right_to_left("pa_Arab"));
    CHECK(l10n::is_locale_right_to_left("pa-Arab-PK"));
    CHECK(l10n::is_locale_right_to_left("az_Arab"));
    CHECK(l10n::is_locale_right_to_left("yi_Hebr"));
    CHECK(l10n::is_locale_right_to_left("syr_Syrc"));
    CHECK(l10n::is_locale_right_to_left("dv_Thaa"));
    CHECK(l10n::is_locale_right_to_left("ff_Adlm"));
    CHECK(l10n::is_locale_right_to_left("pa_PK"));
    CHECK(l10n::is_locale_right_to_left("ff"));
    CHECK(l10n::is_locale_right_to_left("ar-EG"));
    CHECK(l10n::is_locale_right_to_left("iw"));
    CHECK_FALSE(l10n::is_locale_right_to_left("pa_Guru"));
    CHECK_FALSE(l10n::is_locale_right_to_left("ar_Latn"));
    CHECK_FALSE(l10n::is_locale_right_to_left("ff_Latn"));
    CHECK_FALSE(l10n::is_locale_right_to_left("ff_SN"));
    CHECK_FALSE(l10n::is_locale_right_to_left("en_Latn"));
}
