#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/l10n/icu.hpp"
#include "slash/l10n/l10n.hpp"
#include "slash/l10n/xliff.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/world.hpp"

#include <doctest/doctest.h>

#include <limits>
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
        "{count, plural, offset:+1 =0 {Nobody} =1 {{host}} one {{host} and # other} "
        "other {{host} and # others}}",
        pl_offset_args, "en_US");
    REQUIRE(pl_off.ok());
    CHECK(pl_off.value() == "Sam and 3 others");

    auto dec_exact =
        format_icu_message("{v, plural, =1.5 {one and a half} other {#}}", {{"v", 1.5}}, "en_US");
    REQUIRE(dec_exact.ok());
    CHECK(dec_exact.value() == "one and a half");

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

    CHECK(format_number("pl_PL", 12.5, "currency") == "12,50 zł");
    CHECK(format_number("uk_UA", 12.5, "currency") == "12,50 ₴");
    CHECK(format_number("cs_CZ", 12.5, "currency") == "12,50 Kč");
    CHECK(format_number("pt_BR", 1234.5, "currency") == "R$1.234,50");
    CHECK(format_number("es_AR", 1234.5, "currency") == "$1.234,50");

    auto dt_en = format_icu_message("{when, date, short}", args, "en_US");
    REQUIRE(dt_en.ok());
    CHECK(dt_en.value() == "01/02/2027");

    auto dt_ja = format_icu_message("{when, date, short}", args, "ja_JP");
    REQUIRE(dt_ja.ok());
    CHECK(dt_ja.value() == "2027/01/02");

    CHECK(format_date("fr_FR", "2027-01-02", "long") == "2 janvier 2027");
    CHECK(format_date("de_DE", "2027-01-02", "long") == "2. Januar 2027");
    CHECK(format_date("en_US", "2027-02-31", "short") == "2027-02-31");

    auto escaped = format_icu_message("Literal '{braces}' and it''s ok", args, "en_US");
    REQUIRE(escaped.ok());
    CHECK(escaped.value() == "Literal {braces} and it's ok");

    auto select_hash =
        format_icu_message("{g, select, a {Issue '#1} other {ok}}", {{"g", "a"}}, "en_US");
    REQUIRE(select_hash.ok());
    CHECK(select_hash.value() == "Issue '#1");

    auto plural_quoted_hash =
        format_icu_message("{n, plural, one {'#}' literal} other {#}}", {{"n", 1}}, "en_US");
    REQUIRE(plural_quoted_hash.ok());
    CHECK(plural_quoted_hash.value() == "#} literal");

    const std::string huge = format_number("en_US", 1e100, "integer");
    CHECK(huge.size() > 100U);
    CHECK(format_number("en_US", std::numeric_limits<double>::quiet_NaN(), "integer") == "0");
    CHECK(format_number("en_US", std::numeric_limits<double>::infinity(), "currency") == "$0");

    CHECK(cldr_cardinal_category("ru", 1) == "one");
    CHECK(cldr_cardinal_category("ru", 3) == "few");
    CHECK(cldr_cardinal_category("ru", 5) == "many");
    CHECK(cldr_cardinal_category("ru", 11) == "many");
    CHECK(cldr_cardinal_category("ru", 1e20) == "many");
    CHECK_FALSE(cldr_cardinal_category("ru", 1e100).empty());
    CHECK(cldr_cardinal_category("ru", std::numeric_limits<double>::quiet_NaN()) == "other");
    CHECK(cldr_cardinal_category("ar", 0) == "zero");
    CHECK(cldr_cardinal_category("ar", 2) == "two");
    CHECK(cldr_cardinal_category("ja", 1) == "other");
    CHECK(cldr_ordinal_category("en", std::numeric_limits<std::int64_t>::min()) == "other");

    auto huge_ord =
        format_icu_message("{n, selectordinal, one {#st} other {#th}}", {{"n", 1e100}}, "en_US");
    REQUIRE(huge_ord.ok());

    std::string deep = "leaf";
    for (int d = 0; d < 35; ++d) {
        deep = "{g, select, a {" + deep + "} other {x}}";
    }
    CHECK_FALSE(format_icu_message(deep, {{"g", "a"}}, "en_US").ok());

    CHECK_FALSE(format_icu_message("{price, number, bogus}", args, "en").ok());
    CHECK_FALSE(format_icu_message("{unclosed", args, "en").ok());
    CHECK_FALSE(format_icu_message("stray }", args, "en").ok());
}

TEST_CASE("XLIFF 1.2 and 2.0 parse, export, and round-trip losslessly with XML escaping, CDATA, "
          "comments, plurals, and diagnostics") {
    Translation fr;
    fr.set_locale("fr_CA");
    fr.add_message("Hello & <World>", "Bonjour & <Monde>");
    fr.add_message("Play", "Jouer", "menu");
    fr.add_plural_message("%d cat", {"%d chat", "%d chats"});

    const std::string x12 = write_xliff_12(fr, "en", "ui");
    auto parsed12 = read_translation_file("messages.xlf", x12);
    REQUIRE(parsed12.ok());
    REQUIRE(parsed12.value().translations.size() == 1U);
    CHECK(parsed12.value().translations[0].locale() == "fr_CA");
    REQUIRE(parsed12.value().translations[0].message("Hello & <World>") != nullptr);
    CHECK(*parsed12.value().translations[0].message("Hello & <World>") == "Bonjour & <Monde>");
    REQUIRE(parsed12.value().translations[0].message("Play", "menu") != nullptr);
    CHECK(*parsed12.value().translations[0].message("Play", "menu") == "Jouer");
    REQUIRE(parsed12.value().translations[0].plural_message("%d cat", 1) != nullptr);
    CHECK(*parsed12.value().translations[0].plural_message("%d cat", 1) == "%d chat");
    REQUIRE(parsed12.value().translations[0].plural_message("%d cat", 2) != nullptr);
    CHECK(*parsed12.value().translations[0].plural_message("%d cat", 2) == "%d chats");

    const std::string x20 = write_xliff_20(fr, "en", "ui");
    auto parsed20 = read_translation_file("messages.xliff", x20);
    REQUIRE(parsed20.ok());
    REQUIRE(parsed20.value().translations.size() == 1U);
    CHECK(parsed20.value().translations[0].locale() == "fr_CA");
    REQUIRE(parsed20.value().translations[0].message("Hello & <World>") != nullptr);
    CHECK(*parsed20.value().translations[0].message("Hello & <World>") == "Bonjour & <Monde>");
    REQUIRE(parsed20.value().translations[0].message("Play", "menu") != nullptr);
    CHECK(*parsed20.value().translations[0].message("Play", "menu") == "Jouer");
    REQUIRE(parsed20.value().translations[0].plural_message("%d cat", 1) != nullptr);
    CHECK(*parsed20.value().translations[0].plural_message("%d cat", 1) == "%d chat");
    REQUIRE(parsed20.value().translations[0].plural_message("%d cat", 2) != nullptr);
    CHECK(*parsed20.value().translations[0].plural_message("%d cat", 2) == "%d chats");

    const std::string xml_edge =
        "<xliff version=\"1.2\">\n"
        "  <file source-language=\"en\" target-language=\"de\">\n"
        "    <body>\n"
        "      <!-- <trans-unit id=\"0\"><source>Ghost</source><target>Geist</target></trans-unit> "
        "-->\n"
        "      <trans-unit id=\"1\">\n"
        "        <source><![CDATA[a < b & c]]></source>\n"
        "        <target>x <ph id=\"1\">%s</ph>&lt; y</target>\n"
        "      </trans-unit>\n"
        "      <trans-unit id=\"2\"/>\n"
        "    </body>\n"
        "  </file>\n"
        "</xliff>\n";
    auto parsed_edge = read_xliff(xml_edge);
    REQUIRE(parsed_edge.ok());
    REQUIRE(parsed_edge.value().translations.size() == 1U);
    CHECK(parsed_edge.value().translations[0].message("Ghost") == nullptr);
    REQUIRE(parsed_edge.value().translations[0].message("a < b & c") != nullptr);
    CHECK(*parsed_edge.value().translations[0].message("a < b & c") == "x < y");
    REQUIRE(parsed_edge.value().problems.size() == 1U);
    CHECK(parsed_edge.value().problems[0].line == 9);

    const std::string xml_v2_self_closing =
        "<xliff version=\"2.0\" srcLang=\"en\" trgLang=\"fr\">\n"
        "  <file id=\"f1\">\n"
        "    <unit id=\"u1\">\n"
        "      <segment/>\n"
        "    </unit>\n"
        "  </file>\n"
        "</xliff>\n";
    auto parsed_v2_sc = read_xliff(xml_v2_self_closing);
    REQUIRE(parsed_v2_sc.ok());
    REQUIRE(parsed_v2_sc.value().problems.size() == 1U);
    CHECK(parsed_v2_sc.value().problems[0].line == 4);

    const std::string xml_unclosed =
        "<xliff version=\"1.2\"><file source-language=\"en\" target-language=\"fr\">"
        "<trans-unit id=\"1\"><source>Hi</source></file></xliff>";
    auto parsed_unclosed = read_xliff(xml_unclosed);
    REQUIRE(parsed_unclosed.ok());
    CHECK_FALSE(parsed_unclosed.value().problems.empty());

    CHECK_FALSE(read_xliff("<not-xliff/>").ok());
}

TEST_CASE("translation_remaps resolves locale fallback chain and integrates with world l10n") {
    const json::Value cfg = json::parse(R"({
        "fallback": "fr",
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
    CHECK(remap_asset_path(s, "de_DE", "audio/vo/intro.ogg") == "audio/vo/intro.fr.ogg");
    CHECK(remap_asset_path(s, "fr_CA", "audio/vo/unmapped.ogg") == "audio/vo/unmapped.ogg");

    const json::Value bad_schema = json::parse(R"({
        "translation_remaps": {
            "audio/a.ogg": {
                "de": 42
            }
        }
    })")
                                       .value();
    CHECK_FALSE(validate_settings(bad_schema, "/l10n").empty());

    const json::Value bad = json::parse(R"({
        "translation_remaps": {
            "../escape.ogg": {
                "fr": "audio/ok.ogg"
            },
            "audio/a.ogg": {
                "1234": "../bad.ogg",
                "fr-CA": "audio/a.fr_CA.ogg",
                "fr_CA": "audio/a.dup.ogg"
            }
        }
    })")
                                .value();
    const auto bad_errors = validate_settings(bad, "/l10n");
    CHECK(bad_errors.size() >= 4U);
    bool saw_escaped_ptr = false;
    for (const auto& err : bad_errors) {
        if (err.path.find("audio~1a.ogg") != std::string::npos) {
            saw_escaped_ptr = true;
        }
    }
    CHECK(saw_escaped_ptr);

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
