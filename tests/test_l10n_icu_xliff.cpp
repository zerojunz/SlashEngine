#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/l10n/icu.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/l10n/xliff.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <string>

namespace {

using namespace slash;
using namespace slash::l10n;

TEST_CASE("ICU MessageFormat handles positional/named args, select, plural, selectordinal, and "
          "locale-aware number/date formatting") {
    const FormatArgs args{
        {"0", "Alice"}, {"1", "Bob"},      {"gender", "female"}, {"count", 1},
        {"rank", 3},    {"price", 1234.5}, {"ratio", 0.42},      {"when", "2027-01-02"},
    };

    auto swapped = format_icu_message("{1} greets {0}", args, "en_US");
    REQUIRE(swapped.ok());
    CHECK(swapped.value() == "Bob greets Alice");

    auto sel = format_icu_message(
        "{gender, select, male {He} female {She} other {They}} found the key.", args, "en_US");
    REQUIRE(sel.ok());
    CHECK(sel.value() == "She found the key.");

    auto pl_one = format_icu_message("{count, plural, =0 {no items} one {# item} other {# items}}",
                                     args, "en_US");
    REQUIRE(pl_one.ok());
    CHECK(pl_one.value() == "1 item");

    FormatArgs pl_offset_args{{"count", 4}, {"host", "Sam"}};
    auto pl_off = format_icu_message(
        "{count, plural, offset:1 =0 {Nobody} =1 {{host}} one {{host} and # other} "
        "other {{host} and # others}}",
        pl_offset_args, "en_US");
    REQUIRE(pl_off.ok());
    CHECK(pl_off.value() == "Sam and 3 others");

    auto ord = format_icu_message(
        "Finished {rank, selectordinal, one {#st} two {#nd} few {#rd} other {#th}}", args, "en_US");
    REQUIRE(ord.ok());
    CHECK(ord.value() == "Finished 3rd");

    auto cur_us =
        format_icu_message("{price, number, currency} ({ratio, number, percent})", args, "en_US");
    REQUIRE(cur_us.ok());
    CHECK(cur_us.value() == "$1,234.50 (42%)");

    auto cur_de = format_icu_message("{price, number, currency}", args, "de_DE");
    REQUIRE(cur_de.ok());
    CHECK(cur_de.value() == "1.234,50 €");

    auto cur_ja = format_icu_message("{price, number, currency}", args, "ja_JP");
    REQUIRE(cur_ja.ok());
    CHECK(cur_ja.value() == "¥1,235");

    auto dt_en = format_icu_message("{when, date, short}", args, "en_US");
    REQUIRE(dt_en.ok());
    CHECK(dt_en.value() == "01/02/2027");

    auto dt_ja = format_icu_message("{when, date, short}", args, "ja_JP");
    REQUIRE(dt_ja.ok());
    CHECK(dt_ja.value() == "2027/01/02");

    auto escaped = format_icu_message("Literal '{braces}' and it''s ok", args, "en_US");
    REQUIRE(escaped.ok());
    CHECK(escaped.value() == "Literal {braces} and it's ok");

    CHECK(cldr_cardinal_category("ru", 1) == "one");
    CHECK(cldr_cardinal_category("ru", 3) == "few");
    CHECK(cldr_cardinal_category("ru", 5) == "many");
    CHECK(cldr_cardinal_category("ru", 11) == "many");
    CHECK(cldr_cardinal_category("ar", 0) == "zero");
    CHECK(cldr_cardinal_category("ar", 2) == "two");
    CHECK(cldr_cardinal_category("ja", 1) == "other");

    CHECK_FALSE(format_icu_message("{unclosed", args, "en").ok());
    CHECK_FALSE(format_icu_message("stray }", args, "en").ok());
}

TEST_CASE("XLIFF 1.2 and 2.0 parse, export, and round-trip losslessly with XML escaping") {
    Translation fr;
    fr.set_locale("fr_CA");
    fr.add_message("Hello & <World>", "Bonjour & <Monde>");
    fr.add_message("Play", "Jouer", "menu");

    const std::string x12 = write_xliff_12(fr, "en", "ui");
    auto parsed12 = read_translation_file("messages.xlf", x12);
    REQUIRE(parsed12.ok());
    REQUIRE(parsed12.value().translations.size() == 1U);
    CHECK(parsed12.value().translations[0].locale() == "fr_CA");
    REQUIRE(parsed12.value().translations[0].message("Hello & <World>") != nullptr);
    CHECK(*parsed12.value().translations[0].message("Hello & <World>") == "Bonjour & <Monde>");
    REQUIRE(parsed12.value().translations[0].message("Play", "menu") != nullptr);
    CHECK(*parsed12.value().translations[0].message("Play", "menu") == "Jouer");

    const std::string x20 = write_xliff_20(fr, "en", "ui");
    auto parsed20 = read_translation_file("messages.xliff", x20);
    REQUIRE(parsed20.ok());
    REQUIRE(parsed20.value().translations.size() == 1U);
    CHECK(parsed20.value().translations[0].locale() == "fr_CA");
    REQUIRE(parsed20.value().translations[0].message("Hello & <World>") != nullptr);
    CHECK(*parsed20.value().translations[0].message("Hello & <World>") == "Bonjour & <Monde>");
    REQUIRE(parsed20.value().translations[0].message("Play", "menu") != nullptr);
    CHECK(*parsed20.value().translations[0].message("Play", "menu") == "Jouer");

    CHECK_FALSE(read_xliff("<not-xliff/>").ok());
}

TEST_CASE("translation_remaps resolves locale fallback chain and integrates with world l10n") {
    const json::Value cfg = json::parse(R"({
        "fallback": "en",
        "translation_remaps": {
            "audio/vo/intro.ogg": {
                "fr_CA": "audio/vo/intro.fr_CA.ogg",
                "fr": "audio/vo/intro.fr.ogg",
                "ja": "audio/vo/intro.ja.ogg"
            },
            "textures/sign.png": {
                "fr": "textures/sign.fr.png"
            }
        }
    })")
                                .value();
    CHECK(validate_settings(cfg, "/l10n").empty());

    const Settings s = parse_settings(cfg);
    CHECK(remap_asset_path(s, "fr_CA", "audio/vo/intro.ogg") == "audio/vo/intro.fr_CA.ogg");
    CHECK(remap_asset_path(s, "fr_FR", "audio/vo/intro.ogg") == "audio/vo/intro.fr.ogg");
    CHECK(remap_asset_path(s, "fr_CA", "textures/sign.png") == "textures/sign.fr.png");
    CHECK(remap_asset_path(s, "de_DE", "audio/vo/intro.ogg") == "audio/vo/intro.ogg");
    CHECK(remap_asset_path(s, "fr_CA", "audio/vo/unmapped.ogg") == "audio/vo/unmapped.ogg");

    const json::Value bad = json::parse(R"({
        "translation_remaps": {
            "../escape.ogg": {
                "fr": "audio/ok.ogg"
            }
        }
    })")
                                .value();
    CHECK_FALSE(validate_settings(bad, "/l10n").empty());

    world::ComponentRegistry registry;
    world::World w(registry);
    asset::FileSource src;
    src.read = [](std::string_view) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "not found");
    };
    src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> { return std::nullopt; };
    asset::Assets assets(std::move(src));
    install(w, assets, s, "fr_CA");
    CHECK(remap_asset_path(w, "audio/vo/intro.ogg") == "audio/vo/intro.fr_CA.ogg");
    set_locale(w, "ja_JP");
    CHECK(remap_asset_path(w, "audio/vo/intro.ogg") == "audio/vo/intro.ja.ogg");

    const std::string formatted =
        tr_format(w, "Earned {n, plural, one {# coin} other {# coins}}", {{"n", 5}});
    CHECK(formatted == "Earned 5 coins");
}

}
