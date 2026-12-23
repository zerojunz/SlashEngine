#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/platform/fonts.hpp"
#include "slash/text/text.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace asset = slash::asset;
namespace json = slash::json;
namespace text = slash::text;

namespace {

struct MemoryFiles {
    std::map<std::string, std::string, std::less<>> files;
    std::map<std::string, std::int64_t, std::less<>> edits;

    void write(const std::string& path, std::string bytes) {
        files[path] = std::move(bytes);
        ++edits[path];
    }

    asset::FileSource source() {
        return {
            .read = [this](std::string_view path) -> slash::Result<std::string> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return slash::make_error(slash::ErrorCode::NotFound, "no such file");
                }
                return it->second;
            },
            .stamp = [this](std::string_view path) -> std::optional<asset::FileStamp> {
                const auto it = files.find(path);
                if (it == files.end()) {
                    return std::nullopt;
                }
                return asset::FileStamp{.modified = edits.find(path)->second,
                                        .size = it->second.size()};
            },
        };
    }
};

std::string default_font_bytes() {
    const auto bytes = text::default_font();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::vector<std::string> lines_of(const text::TextLayout& layout, std::string_view source) {
    std::vector<std::string> out;
    for (const text::Line& line : layout.lines) {
        out.emplace_back(source.substr(line.start, line.end - line.start));
    }
    return out;
}

text::TextLayout lay_out(text::Fonts& fonts, std::string_view source,
                         const text::LayoutOptions& options = {}) {
    auto layout = fonts.layout(source, options);
    REQUIRE(layout.ok());
    return std::move(layout).value();
}

}

TEST_CASE("the default font measures and shapes text") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);

    auto metrics = fonts.metrics("", 16);
    REQUIRE(metrics.ok());
    MESSAGE("ascent " << metrics.value().ascent << " descent " << metrics.value().descent);
    CHECK(metrics.value().ascent > 10.0F);
    CHECK(metrics.value().descent > 2.0F);

    const text::TextLayout layout = lay_out(fonts, "Hello");
    REQUIRE(layout.lines.size() == 1);
    CHECK(layout.glyphs.size() == 5);
    CHECK(layout.missing == 0);
    float pen = 0.0F;
    for (const text::Glyph& glyph : layout.glyphs) {
        CHECK(glyph.x == doctest::Approx(pen));
        CHECK(glyph.advance == std::round(glyph.advance));
        pen += glyph.advance;
    }
    CHECK(layout.lines[0].width == doctest::Approx(pen));
    CHECK(layout.width == doctest::Approx(pen));
    MESSAGE("Hello is " << layout.width << " px wide");
}

TEST_CASE("text breaks at line breaks and wraps to a width") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);

    const std::string two = "one\ntwo\r\n\nthree";
    const text::TextLayout paragraphs = lay_out(fonts, two);
    CHECK(lines_of(paragraphs, two) == std::vector<std::string>{"one", "two", "", "three"});
    CHECK(
        std::ranges::all_of(paragraphs.lines, [](const text::Line& l) { return l.paragraph_end; }));

    const std::string sentence = "The quick brown fox jumps over the lazy dog";
    const float width = lay_out(fonts, "the lazy dog").width;
    const text::TextLayout wrapped =
        lay_out(fonts, sentence, {.autowrap = text::Autowrap::Word, .width = width});
    CHECK(lines_of(wrapped, sentence) ==
          std::vector<std::string>{"The quick ", "brown fox ", "jumps over ", "the lazy dog"});
    for (const text::Line& line : wrapped.lines) {
        CHECK(line.width <= width);
    }
    CHECK_FALSE(wrapped.lines[0].paragraph_end);
    CHECK(wrapped.lines.back().paragraph_end);
    CHECK(wrapped.lines[0].width == doctest::Approx(lay_out(fonts, "The quick").width));

    const std::string long_word = "a extraordinarily b";
    const float narrow = lay_out(fonts, "extra").width;
    CHECK(lines_of(lay_out(fonts, long_word, {.autowrap = text::Autowrap::Word, .width = narrow}),
                   long_word) == std::vector<std::string>{"a ", "extraordinarily ", "b"});
    const auto smart = lines_of(
        lay_out(fonts, long_word, {.autowrap = text::Autowrap::WordSmart, .width = narrow}),
        long_word);
    CHECK(smart.size() > 3);
    CHECK(smart.front() == "a ");
    CHECK(smart.back().ends_with(" b"));
    const auto arbitrary = lines_of(
        lay_out(fonts, long_word, {.autowrap = text::Autowrap::Arbitrary, .width = narrow}),
        long_word);
    CHECK(arbitrary.front().starts_with("a ex"));

    const std::string hyphen = "well-known";
    CHECK(lines_of(
              lay_out(fonts, hyphen,
                      {.autowrap = text::Autowrap::Word, .width = lay_out(fonts, "well-").width}),
              hyphen) == std::vector<std::string>{"well-", "known"});

    const std::string glued = "10 km";
    CHECK(lay_out(fonts, glued, {.autowrap = text::Autowrap::Word, .width = 1.0F}).lines.size() ==
          1);
}

TEST_CASE("lines break between ideographs but not before closing marks") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    const std::string japanese = "日本語。。";
    const text::TextLayout one = lay_out(fonts, japanese);
    CHECK(one.missing == 5);
    const float box = one.glyphs[0].advance;
    const text::TextLayout wrapped =
        lay_out(fonts, japanese, {.autowrap = text::Autowrap::Word, .width = (box * 3.0F) + 1.0F});
    const auto lines = lines_of(wrapped, japanese);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "日本");
    CHECK(lines[1] == "語。。");
}

TEST_CASE("lines too long are trimmed with an ellipsis") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    const std::string source = "Continue the game";
    const float width = lay_out(fonts, "Continue th").width;

    text::TextLayout chars = lay_out(fonts, source);
    CHECK(fonts.trim(chars, 0, width, text::Overrun::TrimChar));
    CHECK(source.substr(chars.lines[0].start, chars.lines[0].end) == "Continue th");
    CHECK(chars.lines[0].width <= width);

    text::TextLayout words = lay_out(fonts, source);
    CHECK(fonts.trim(words, 0, width, text::Overrun::TrimWordEllipsis));
    CHECK(source.substr(words.lines[0].start, words.lines[0].end) == "Continue");
    CHECK(words.lines[0].width <= width);
    CHECK(words.lines[0].count == 9);

    text::TextLayout fits = lay_out(fonts, source);
    CHECK_FALSE(fonts.trim(fits, 0, 1000.0F, text::Overrun::TrimEllipsis));
}

TEST_CASE("glyph images are made once into atlas pages") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    const text::TextLayout layout = lay_out(fonts, "H ");
    const text::Glyph& h = layout.glyphs[0];

    const auto image = fonts.glyph(h.face, h.index, 16);
    REQUIRE(image.has_value());
    CHECK(fonts.glyph_count() == 1);
    CHECK(image->scale == 1.0F);
    CHECK(image->top < 0.0F);
    REQUIRE(fonts.pages().size() == 1);
    const text::AtlasPage& page = fonts.pages()[0];
    CHECK_FALSE(page.msdf);
    std::size_t covered = 0;
    for (std::uint32_t y = 0; y < image->height; ++y) {
        for (std::uint32_t x = 0; x < image->width; ++x) {
            const std::uint8_t alpha =
                page.pixels[(static_cast<std::size_t>(image->y + y) * page.width) + image->x + x];
            if (x == 0 || y == 0 || x + 1 == image->width || y + 1 == image->height) {
                CHECK(alpha == 0);
            } else if (alpha > 0) {
                ++covered;
            }
        }
    }
    CHECK(covered > 20);
    const std::uint64_t version = page.version;
    CHECK(fonts.glyph(h.face, h.index, 16)->x == image->x);
    CHECK(fonts.pages()[0].version == version);
    CHECK_FALSE(fonts.glyph(h.face, layout.glyphs[1].index, 16).has_value());
    const auto outline = fonts.glyph(h.face, h.index, 16, 8);
    REQUIRE(outline.has_value());
    CHECK(outline->width > image->width);
    CHECK(fonts.glyph_count() == 2);
}

TEST_CASE("font files load through assets and distance field fonts draw from one field") {
    MemoryFiles files;
    files.write("fonts/body.ttf", default_font_bytes());
    files.write(
        "fonts/title.font.json",
        R"({"format": 1, "font": "fonts/body.ttf", "multichannel_signed_distance_field": true})");
    files.write("fonts/broken.ttf", "not a font");
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const text::TextLayout body = lay_out(fonts, "T", {.font = "fonts/body.ttf"});
    CHECK(body.width == lay_out(fonts, "T").width);
    CHECK_FALSE(fonts.face_info(body.glyphs[0].face).msdf);

    const text::TextLayout title =
        lay_out(fonts, "T", {.font = "fonts/title.font.json", .font_size = 96});
    const text::FaceInfo info = fonts.face_info(title.glyphs[0].face);
    CHECK(info.msdf);
    CHECK(info.msdf_pixel_range == 16);
    const auto big = fonts.glyph(title.glyphs[0].face, title.glyphs[0].index, 96);
    const auto small = fonts.glyph(title.glyphs[0].face, title.glyphs[0].index, 24);
    REQUIRE(big.has_value());
    REQUIRE(small.has_value());
    CHECK(big->x == small->x);
    CHECK(big->scale == doctest::Approx(2.0));
    CHECK(small->scale == doctest::Approx(0.5));
    CHECK(fonts.glyph_count() == 1);
    const text::AtlasPage& page = fonts.pages()[0];
    CHECK(page.msdf);
    const auto median = [&](std::uint32_t x, std::uint32_t y) {
        const std::size_t at =
            ((static_cast<std::size_t>(big->y + y) * page.width) + big->x + x) * 4;
        const int r = page.pixels[at];
        const int g = page.pixels[at + 1];
        const int b = page.pixels[at + 2];
        return std::max(std::min(r, g), std::min(std::max(r, g), b));
    };
    const std::uint32_t column = 8 + 4;
    const std::uint32_t bar = 8 + 2;
    CHECK(median(column, bar) > 128);
    CHECK(median(column, big->height - 8 - 2) < 128);

    auto broken = fonts.layout("x", {.font = "fonts/broken.ttf"});
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message == "fonts/broken.ttf is not a TrueType or OpenType font");
    auto missing = fonts.layout("x", {.font = "fonts/none.otf"});
    CHECK_FALSE(missing.ok());
    auto wrong = fonts.layout("x", {.font = "fonts/body.png"});
    REQUIRE_FALSE(wrong.ok());
    CHECK(wrong.error().message == "\"fonts/body.png\" is not a .ttf, .otf or .font.json file");
}

TEST_CASE(".font.json files are checked") {
    auto parsed = json::parse(R"({"format": 1, "font": "a.ttf", "hinting": "normal",
                                  "antialiasing": "none", "msdf_size": 64})");
    REQUIRE(parsed.ok());
    auto settings = text::parse_font(parsed.value());
    REQUIRE(settings.ok());
    CHECK(settings.value().hinting == text::Hinting::Normal);
    CHECK(settings.value().antialiasing == text::Antialiasing::None);
    CHECK(settings.value().msdf_size == 64);

    auto bad = json::parse(R"({"format": 1, "font": "../a.woff", "hinting": "full"})");
    REQUIRE(bad.ok());
    const auto errors = text::validate_font(bad.value());
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].path == "/hinting");
    auto wrong_file = json::parse(R"({"format": 1, "font": "a.woff"})");
    REQUIRE(wrong_file.ok());
    REQUIRE(text::validate_font(wrong_file.value()).size() == 1);
    CHECK(text::validate_font(wrong_file.value())[0].message == "expected a .ttf or .otf file");
}

TEST_CASE("text helpers upper-case and count characters") {
    CHECK(text::to_upper("café ßtraße σοφία "
                         "привет x1") == "CAFÉ ßTRAßE ΣΟΦΊΑ "
                                         "ПРИВЕТ X1");
    CHECK(text::first_characters("héllo", 2) == "hé");
    CHECK(text::first_characters("hi", 5) == "hi");
    CHECK(text::character_index("héllo", 3) == 2);
}

namespace {

std::string bytes_of(const std::vector<std::uint8_t>& bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

std::vector<std::uint32_t> clusters(const text::TextLayout& layout, std::size_t line = 0) {
    std::vector<std::uint32_t> out;
    const text::Line& shown = layout.lines[line];
    for (std::uint32_t g = 0; g < shown.count; ++g) {
        out.push_back(layout.glyphs[shown.first + g].cluster);
    }
    return out;
}

constexpr std::u32string_view kHebrew = U"אבגדהוזחטיכלמנסעפצקרשת";

}

TEST_CASE("box fonts are placeholder fonts made in code") {
    MemoryFiles files;
    files.write("boxes.ttf", bytes_of(text::box_font(U"ab ")));
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    const text::TextLayout layout = lay_out(fonts, "ab ac", {.font = "boxes.ttf", .font_size = 20});
    CHECK(layout.width == 12.0F * 4 + 5.0F);
    CHECK(layout.missing == 1);
    CHECK(layout.metrics.ascent == 16.0F);
    CHECK(layout.metrics.descent == 4.0F);
    const auto image = fonts.glyph(layout.glyphs[0].face, layout.glyphs[0].index, 20);
    REQUIRE(image.has_value());
    CHECK(image->width == 10 + 2);
    CHECK(fonts.face_info(layout.glyphs[0].face).path == "boxes.ttf");
}

TEST_CASE("tab stops set each tab's advance") {
    MemoryFiles files;
    files.write("boxes.ttf", bytes_of(text::box_font(U"abc ")));
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    const auto x_of_last = [&](std::string_view source, std::vector<float> stops) {
        const text::TextLayout layout = lay_out(
            fonts, source, {.font = "boxes.ttf", .font_size = 20, .tab_stops = std::move(stops)});
        REQUIRE_FALSE(layout.glyphs.empty());
        return layout.glyphs.back().x;
    };
    CHECK(x_of_last("a\tb", {20.0F}) == 20.0F);
    CHECK(x_of_last("aa\tb", {20.0F}) == 40.0F);
    CHECK(x_of_last("\t\tb", {20.0F}) == 40.0F);
    CHECK(x_of_last("a\tb\tc", {20.0F, 30.0F}) == 50.0F);
    CHECK(x_of_last("a\tb", {0.0F}) == x_of_last("a\tb", {}));
}

TEST_CASE("text in both directions is ordered as the Unicode Bidirectional Algorithm says") {
    MemoryFiles files;
    files.write("roboto.ttf", default_font_bytes());
    files.write("hebrew.ttf", bytes_of(text::box_font(kHebrew, "Hebrew Boxes")));
    files.write("ui.font.json",
                R"({"format": 1, "font": "roboto.ttf", "fallbacks": ["hebrew.ttf"]})");
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    const text::LayoutOptions ui{.font = "ui.font.json"};

    const text::TextLayout mixed = lay_out(fonts, "abc אבג def", ui);
    CHECK(clusters(mixed) == std::vector<std::uint32_t>{0, 1, 2, 3, 8, 6, 4, 10, 11, 12, 13});
    CHECK_FALSE(mixed.lines[0].rtl);
    CHECK(mixed.missing == 0);
    CHECK(fonts.face_info(mixed.glyphs[4].face).path == "hebrew.ttf");
    CHECK(fonts.face_info(mixed.glyphs[0].face).path == "roboto.ttf");
    for (std::size_t g = 1; g < mixed.glyphs.size(); ++g) {
        CHECK(mixed.glyphs[g].x > mixed.glyphs[g - 1].x);
    }

    const text::TextLayout hebrew = lay_out(fonts, "אב abc גד", ui);
    CHECK(clusters(hebrew) == std::vector<std::uint32_t>{11, 9, 8, 5, 6, 7, 4, 2, 0});
    CHECK(hebrew.lines[0].rtl);

    const text::TextLayout forced =
        lay_out(fonts, "abc", {.font = "ui.font.json", .direction = text::Direction::Rtl});
    CHECK(forced.lines[0].rtl);
    CHECK(clusters(forced) == std::vector<std::uint32_t>{0, 1, 2});
    const text::TextLayout ltr =
        lay_out(fonts, "אב", {.font = "ui.font.json", .direction = text::Direction::Ltr});
    CHECK_FALSE(ltr.lines[0].rtl);
    CHECK(clusters(ltr) == std::vector<std::uint32_t>{2, 0});

    const text::TextLayout two = lay_out(fonts, "abc\nאב", ui);
    CHECK_FALSE(two.lines[0].rtl);
    CHECK(two.lines[1].rtl);

    const text::TextLayout spaced = lay_out(fonts, "אב  ", ui);
    CHECK(clusters(spaced) == std::vector<std::uint32_t>{5, 4, 2, 0});
    CHECK(spaced.glyphs[2].x == 0.0F);
    CHECK(spaced.glyphs[0].x < 0.0F);
    CHECK(spaced.lines[0].width == 20.0F);

    const text::TextLayout wrapped =
        lay_out(fonts, "אבג דהו",
                {.font = "ui.font.json", .autowrap = text::Autowrap::Word, .width = 40.0F});
    REQUIRE(wrapped.lines.size() == 2);
    CHECK(lines_of(wrapped, "אבג דהו") == std::vector<std::string>{"אבג ", "דהו"});
    CHECK(wrapped.lines[0].rtl);
    CHECK(wrapped.lines[1].rtl);
    CHECK(clusters(wrapped, 1) == std::vector<std::uint32_t>{11, 9, 7});
}

TEST_CASE("right-to-left lines are trimmed at their left end") {
    MemoryFiles files;
    files.write("roboto.ttf", default_font_bytes());
    files.write("hebrew.ttf", bytes_of(text::box_font(kHebrew)));
    files.write("ui.font.json",
                R"({"format": 1, "font": "roboto.ttf", "fallbacks": ["hebrew.ttf"]})");
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    text::TextLayout layout = lay_out(fonts, "אבגדהו", {.font = "ui.font.json"});
    REQUIRE(layout.width == 60.0F);
    const float ellipsis = lay_out(fonts, "…").width;
    CHECK(fonts.trim(layout, 0, 20.0F + ellipsis, text::Overrun::TrimEllipsis));
    const text::Line& line = layout.lines[0];
    CHECK(line.count == 3);
    CHECK(clusters(layout) == std::vector<std::uint32_t>{4, 2, 0});
    CHECK(layout.glyphs[line.first].x == 0.0F);
    CHECK(line.width <= 20.0F + ellipsis);
}

TEST_CASE("fallback fonts are tried in order, those for the text's language and script first") {
    MemoryFiles files;
    files.write("roboto.ttf", default_font_bytes());
    files.write("first.ttf", bytes_of(text::box_font(kHebrew, "First")));
    files.write("second.ttf", bytes_of(text::box_font(kHebrew, "Second")));
    files.write("not_hebrew.font.json",
                R"({"format": 1, "font": "first.ttf", "language_support": {"he": false}})");
    files.write("not_hebrew_script.font.json",
                R"({"format": 1, "font": "first.ttf", "script_support": {"Hebr": false}})");
    files.write("plain.font.json", R"({"format": 1, "font": "roboto.ttf",
                                       "fallbacks": ["first.ttf", "second.ttf"]})");
    files.write("by_language.font.json", R"({"format": 1, "font": "roboto.ttf",
        "fallbacks": ["not_hebrew.font.json", "second.ttf"]})");
    files.write("by_script.font.json", R"({"format": 1, "font": "roboto.ttf",
        "fallbacks": ["not_hebrew_script.font.json", "second.ttf"]})");
    files.write("loop.font.json",
                R"({"format": 1, "font": "roboto.ttf", "fallbacks": ["loop.font.json"]})");
    files.write("broken.font.json",
                R"({"format": 1, "font": "roboto.ttf", "fallbacks": ["none.ttf"]})");
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);
    const auto face_of = [&](std::string_view font, std::string language = "") {
        const text::TextLayout layout =
            lay_out(fonts, "א", {.font = std::string(font), .language = std::move(language)});
        return fonts.face_info(layout.glyphs[0].face).path;
    };
    CHECK(face_of("plain.font.json") == "first.ttf");
    CHECK(face_of("by_language.font.json") == "first.ttf");
    CHECK(face_of("by_language.font.json", "he") == "second.ttf");
    CHECK(face_of("by_language.font.json", "he-IL") == "second.ttf");
    CHECK(face_of("by_script.font.json") == "second.ttf");
    CHECK(lay_out(fonts, "a", {.font = "loop.font.json"}).missing == 0);
    auto broken = fonts.layout("a", {.font = "broken.font.json"});
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message.starts_with("fallback none.ttf of broken.font.json: "));
}

TEST_CASE("fonts installed on the machine draw what a game's fonts can't") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    const std::string hebrew = "שלום";
    if (slash::platform::system_fonts_for("ש", "he", "Hebr").empty()) {
        CHECK(lay_out(fonts, hebrew).missing == 4);
        return;
    }
    const text::TextLayout layout = lay_out(fonts, hebrew, {.language = "he"});
    CHECK(layout.missing == 0);
    CHECK(layout.system == 4);
    const text::FaceInfo info = fonts.face_info(layout.glyphs[0].face);
    CHECK(info.system);
    CHECK_FALSE(info.path.empty());
    CHECK(layout.lines[0].rtl);
    fonts.set_system_fallback(false);
    CHECK_FALSE(fonts.system_fallback());
    const text::TextLayout without = lay_out(fonts, hebrew);
    CHECK(without.missing == 4);
    CHECK(without.system == 0);
}

TEST_CASE(".font.json fallbacks and support lists are checked") {
    auto parsed =
        json::parse(R"({"format": 1, "font": "a.ttf", "fallbacks": ["b.otf", "c.font.json"],
                                  "allow_system_fallback": false,
                                  "language_support": {"ja": true, "zh-Hant": false, "*": false},
                                  "script_support": {"Hani": true}})");
    REQUIRE(parsed.ok());
    auto settings = text::parse_font(parsed.value());
    REQUIRE(settings.ok());
    CHECK(settings.value().fallbacks == std::vector<std::string>{"b.otf", "c.font.json"});
    CHECK_FALSE(settings.value().allow_system_fallback);
    CHECK(settings.value().language_support.at("zh-Hant") == false);
    CHECK(settings.value().script_support.at("Hani"));

    auto bad = json::parse(R"({"format": 1, "font": "a.ttf", "fallbacks": ["b.woff", "../c.ttf"],
                               "language_support": {"japanese": true},
                               "script_support": {"hani": true}})");
    REQUIRE(bad.ok());
    std::vector<std::string> messages;
    for (const json::ValidationError& error : text::validate_font(bad.value())) {
        messages.push_back(error.path + ": " + error.message);
    }
    CHECK(messages ==
          std::vector<std::string>{
              "/fallbacks/0: expected a .ttf, .otf or .font.json file",
              "/fallbacks/1: expected a path inside the project folder, separated by '/', with "
              "no \".\" or \"..\" parts",
              "/language_support/japanese: expected a BCP 47 language code such as \"ja\" or "
              "\"zh-Hant\", or \"*\"",
              "/script_support/hani: expected an ISO 15924 script code such as \"Latn\" or "
              "\"Hani\", or \"*\""});
    CHECK(text::is_language_code("sr-Latn-RS"));
    CHECK_FALSE(text::is_language_code("x"));
    CHECK(text::is_script_code("Arab"));
    CHECK_FALSE(text::is_script_code("ARAB"));
}

TEST_CASE("character breaks keep accents, emoji sequences, flags and Hangul syllables whole") {
    using Breaks = std::vector<std::uint32_t>;
    CHECK(text::character_breaks(U"").empty());
    CHECK(text::character_breaks(U"ab") == Breaks{1, 2});
    CHECK(text::character_breaks(U"éx") == Breaks{2, 3});
    CHECK(text::character_breaks(U"\r\n") == Breaks{2});
    CHECK(text::character_breaks(U"\U0001F468‍\U0001F469‍\U0001F467!") == Breaks{5, 6});
    CHECK(text::character_breaks(U"\U0001F1EF\U0001F1F5\U0001F1FA\U0001F1F8") == Breaks{2, 4});
    CHECK(text::character_breaks(U"\U0001F44B\U0001F3FD") == Breaks{2});
    CHECK(text::character_breaks(U"각가") == Breaks{3, 4});
}

TEST_CASE("a shaped line gives carets, selections, hit tests and words") {
    MemoryFiles files;
    files.write("boxes.ttf", bytes_of(text::box_font(U"abcd ")));
    files.write("hebrew.ttf", bytes_of(text::box_font(kHebrew, "Hebrew Boxes")));
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);
    fonts.set_system_fallback(false);

    const std::string source = "ab cd";
    const text::TextLayout layout = lay_out(fonts, source, {.font = "boxes.ttf", .font_size = 20});
    const text::ShapedLine line(source, layout);
    CHECK(line.width() == 53.0F);
    CHECK(line.end() == 5);
    REQUIRE(line.clusters().size() == 5);
    CHECK(line.clusters()[3].x == 29.0F);
    CHECK(line.clusters()[2].space);

    text::ShapedLine::Carets carets = line.carets(0);
    CHECK_FALSE(carets.leading.found);
    CHECK(carets.trailing.found);
    CHECK(carets.trailing.x == 0.0F);
    carets = line.carets(2);
    CHECK(carets.leading.x == 24.0F);
    CHECK(carets.trailing.x == 24.0F);
    CHECK(carets.leading.direction == text::Direction::Ltr);
    CHECK(line.carets(5).leading.x == 53.0F);

    CHECK(line.hit_test(-5.0F) == 0);
    CHECK(line.hit_test(13.0F) == 1);
    CHECK(line.hit_test(20.0F) == 2);
    CHECK(line.hit_test(100.0F) == 5);
    CHECK(line.selection(1, 4) == std::vector<std::pair<float, float>>{{12.0F, 41.0F}});
    CHECK(line.word_breaks() == std::vector<std::uint32_t>{0, 2, 3, 5});
    CHECK(line.next_character(2) == 3);
    CHECK(line.previous_character(2) == 1);
    CHECK(line.dominant_direction(0, 5) == text::Direction::Ltr);

    const std::string hebrew = "אב";
    const text::TextLayout rtl = lay_out(fonts, hebrew, {.font = "hebrew.ttf", .font_size = 20});
    const text::ShapedLine rtl_line(hebrew, rtl);
    CHECK(rtl_line.carets(0).trailing.x == 24.0F);
    CHECK(rtl_line.carets(0).trailing.direction == text::Direction::Rtl);
    CHECK(rtl_line.carets(2).leading.x == 0.0F);
    CHECK(rtl_line.hit_test(20.0F) == 0);
    CHECK(rtl_line.hit_test(2.0F) == 2);
    CHECK(rtl_line.dominant_direction(0, 2) == text::Direction::Rtl);
}

TEST_CASE("a stray UTF-8 lead byte does not hide the line break after it") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);

    const std::string stray = "ab\xE2\ncd";
    CHECK(lines_of(lay_out(fonts, stray), stray) == std::vector<std::string>{"ab\xE2", "cd"});
    const std::string lead = "\xF0\n\n";
    CHECK(lay_out(fonts, lead).lines.size() == 3);
    const std::string euro = "\xE2\x82\xAC\nx";
    CHECK(lines_of(lay_out(fonts, euro), euro) == std::vector<std::string>{"\xE2\x82\xAC", "x"});
}

TEST_CASE("grayscale atlas pages use R8 bytes and track dirty sub-rects") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);

    const text::TextLayout layout = lay_out(fonts, "AB");
    const auto first = fonts.glyph(layout.glyphs[0].face, layout.glyphs[0].index, 16);
    REQUIRE(first.has_value());
    REQUIRE(fonts.pages().size() == 1);
    const text::AtlasPage& page = fonts.pages()[0];
    CHECK_FALSE(page.msdf);
    CHECK(page.bytes_per_texel() == 1U);
    CHECK(page.byte_size() == std::size_t{page.width} * page.height);
    CHECK(page.byte_size() == 1024U * 1024U);
    const std::uint64_t uploaded = page.version;
    CHECK(page.dirty_regions_since(uploaded).empty());

    const auto second = fonts.glyph(layout.glyphs[1].face, layout.glyphs[1].index, 16);
    REQUIRE(second.has_value());
    const std::vector<text::DirtyRect> dirty = fonts.pages()[0].dirty_regions_since(uploaded);
    REQUIRE(dirty.size() == 1);
    CHECK(dirty[0].x == second->x);
    CHECK(dirty[0].y == second->y);
    CHECK(dirty[0].width == second->width);
    CHECK(dirty[0].height == second->height);
    const std::size_t upload_bytes =
        std::size_t{dirty[0].width} * dirty[0].height * fonts.pages()[0].bytes_per_texel();
    CHECK(upload_bytes < 16U * 1024U);
}

TEST_CASE("hot-reloading a font reclaims old faces, glyphs, and pages") {
    MemoryFiles files;
    const std::string primary = default_font_bytes();
    const std::vector<std::uint8_t> boxes = text::box_font(U"Hello", "Boxes");
    const std::string alternate(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    files.write("fonts/live.ttf", primary);
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const auto extract_bitmap = [&](const text::GlyphImage& image) {
        const text::AtlasPage& page = fonts.pages()[image.page];
        const std::size_t bpp = page.bytes_per_texel();
        std::vector<std::uint8_t> out(std::size_t{image.width} * image.height * bpp);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const std::size_t src =
                ((static_cast<std::size_t>(image.y + row) * page.width) + image.x) * bpp;
            const std::size_t dst = static_cast<std::size_t>(row) * image.width * bpp;
            std::copy_n(page.pixels.data() + src, static_cast<std::size_t>(image.width) * bpp,
                        out.data() + dst);
        }
        return out;
    };

    const text::TextLayout initial = lay_out(fonts, "Hello", {.font = "fonts/live.ttf"});
    const auto first_glyph = fonts.glyph(initial.glyphs[0].face, initial.glyphs[0].index, 24);
    REQUIRE(first_glyph.has_value());
    const std::vector<std::uint8_t> first_bitmap = extract_bitmap(*first_glyph);
    const float first_width = initial.width;
    for (const text::Glyph& glyph : initial.glyphs) {
        CHECK(fonts.glyph(glyph.face, glyph.index, 24).has_value());
    }
    const std::size_t baseline_faces = fonts.face_count();
    const std::size_t baseline_glyphs = fonts.glyph_count();
    const std::size_t baseline_pages = fonts.pages().size();
    REQUIRE(baseline_pages == 1);

    std::uint64_t prev_gen = fonts.generation();
    for (int i = 0; i < 10; ++i) {
        const bool use_alt = (i % 2) == 0;
        files.write("fonts/live.ttf", use_alt ? alternate : primary);
        CHECK_FALSE(assets.poll().empty());
        const text::TextLayout reloaded = lay_out(fonts, "Hello", {.font = "fonts/live.ttf"});
        CHECK(fonts.generation() > prev_gen);
        prev_gen = fonts.generation();
        const auto reloaded_glyph =
            fonts.glyph(reloaded.glyphs[0].face, reloaded.glyphs[0].index, 24);
        REQUIRE(reloaded_glyph.has_value());
        const std::vector<std::uint8_t> reloaded_bitmap = extract_bitmap(*reloaded_glyph);
        if (use_alt) {
            CHECK(reloaded_bitmap != first_bitmap);
        } else {
            CHECK(reloaded.width == doctest::Approx(first_width));
            CHECK(reloaded_bitmap == first_bitmap);
        }
        for (const text::Glyph& glyph : reloaded.glyphs) {
            CHECK(fonts.glyph(glyph.face, glyph.index, 24).has_value());
        }
    }
    CHECK(fonts.face_count() == baseline_faces);
    CHECK(fonts.glyph_count() == baseline_glyphs);
    CHECK(fonts.pages().size() == baseline_pages);

    const std::uint64_t before_fail_gen = fonts.generation();
    files.write("fonts/live.ttf", "not a valid font");
    CHECK_FALSE(assets.poll().empty());
    CHECK_FALSE(fonts.layout("Hello", {.font = "fonts/live.ttf"}).ok());
    CHECK(fonts.generation() == before_fail_gen);
    const auto still_valid = fonts.glyph(initial.glyphs[0].face, initial.glyphs[0].index, 24);
    REQUIRE(still_valid.has_value());
    CHECK(extract_bitmap(*still_valid) == first_bitmap);

    files.write("fonts/live.ttf", alternate);
    CHECK_FALSE(assets.poll().empty());
    const text::TextLayout recovered = lay_out(fonts, "Hello", {.font = "fonts/live.ttf"});
    CHECK(fonts.generation() > before_fail_gen);
    const auto recovered_glyph =
        fonts.glyph(recovered.glyphs[0].face, recovered.glyphs[0].index, 24);
    REQUIRE(recovered_glyph.has_value());
    CHECK(extract_bitmap(*recovered_glyph) != first_bitmap);
}

TEST_CASE("mixed-face reload compacts shared page and always bumps generation") {
    MemoryFiles files;
    const std::string primary = default_font_bytes();
    const std::vector<std::uint8_t> boxes = text::box_font(U"A", "Boxes");
    const std::string alternate(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    files.write("fonts/keep.ttf", primary);
    files.write("fonts/churn.ttf", primary);
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const text::TextLayout kept = lay_out(fonts, "a", {.font = "fonts/keep.ttf"});
    const auto kept_img = fonts.glyph(kept.glyphs[0].face, kept.glyphs[0].index, 16);
    REQUIRE(kept_img.has_value());
    REQUIRE(kept_img->page == 0);
    const text::TextLayout initial_churn = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto initial_churn_img =
        fonts.glyph(initial_churn.glyphs[0].face, initial_churn.glyphs[0].index, 384);
    REQUIRE(initial_churn_img.has_value());
    CHECK(fonts.pages().size() == 1);

    std::uint64_t prev_gen = fonts.generation();
    for (int i = 0; i < 12; ++i) {
        files.write("fonts/churn.ttf", (i % 2) == 0 ? alternate : primary);
        CHECK_FALSE(assets.poll().empty());
        const text::TextLayout churn = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
        CHECK(fonts.generation() > prev_gen);
        prev_gen = fonts.generation();
        const auto churn_img = fonts.glyph(churn.glyphs[0].face, churn.glyphs[0].index, 384);
        REQUIRE(churn_img.has_value());
        CHECK(fonts.pages().size() == 1);
    }
    CHECK(fonts.pages().size() == 1);
}

TEST_CASE("pinned shared-page overlay reload compacts on frame end and preserves stable bitmap") {
    MemoryFiles files;
    const std::string primary = default_font_bytes();
    const std::vector<std::uint8_t> boxes = text::box_font(U"A", "Boxes");
    const std::string alternate(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    files.write("fonts/keep.ttf", primary);
    files.write("fonts/churn.ttf", primary);
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const auto extract_bitmap = [&](const text::GlyphImage& image) {
        const text::AtlasPage& page = fonts.pages()[image.page];
        const std::size_t bpp = page.bytes_per_texel();
        std::vector<std::uint8_t> out(std::size_t{image.width} * image.height * bpp);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const std::size_t src =
                ((static_cast<std::size_t>(image.y + row) * page.width) + image.x) * bpp;
            const std::size_t dst = static_cast<std::size_t>(row) * image.width * bpp;
            std::copy_n(page.pixels.data() + src, static_cast<std::size_t>(image.width) * bpp,
                        out.data() + dst);
        }
        return out;
    };

    const text::TextLayout kept = lay_out(fonts, "a", {.font = "fonts/keep.ttf"});
    const std::uint32_t kept_face = kept.glyphs[0].face;
    const std::uint32_t kept_index = kept.glyphs[0].index;
    const auto kept_img = fonts.glyph(kept_face, kept_index, 16);
    REQUIRE(kept_img.has_value());
    REQUIRE(kept_img->page == 0);
    const std::vector<std::uint8_t> expected_bitmap = extract_bitmap(*kept_img);

    const text::TextLayout initial_churn = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto initial_churn_img =
        fonts.glyph(initial_churn.glyphs[0].face, initial_churn.glyphs[0].index, 384);
    REQUIRE(initial_churn_img.has_value());
    REQUIRE(initial_churn_img->page == 0);
    CHECK(fonts.pages().size() == 1);

    for (int i = 0; i < 12; ++i) {
        std::uint64_t pinned_inc = 0;
        {
            const text::Fonts::FramePin pin = fonts.pin_frame();
            const auto main_hit = fonts.glyph(kept_face, kept_index, 16);
            REQUIRE(main_hit.has_value());
            REQUIRE(main_hit->page == 0);
            pinned_inc = fonts.pages()[0].incarnation;

            files.write("fonts/churn.ttf", (i % 2) == 0 ? alternate : primary);
            CHECK_FALSE(assets.poll().empty());
            const text::TextLayout churn = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
            CHECK(fonts.pages()[0].incarnation == pinned_inc);
            const auto churn_img = fonts.glyph(churn.glyphs[0].face, churn.glyphs[0].index, 384);
            REQUIRE(churn_img.has_value());
            CHECK(churn_img->page == 0);
            CHECK(fonts.pages().size() == 1);
            CHECK(extract_bitmap(*main_hit) == expected_bitmap);
        }
        CHECK(fonts.pages().size() == 1);
        CHECK(fonts.pages()[0].incarnation != pinned_inc);
        const auto after_compact = fonts.glyph(kept_face, kept_index, 16);
        REQUIRE(after_compact.has_value());
        REQUIRE(after_compact->page == 0);
        CHECK(after_compact->width == kept_img->width);
        CHECK(after_compact->height == kept_img->height);
        CHECK(extract_bitmap(*after_compact) == expected_bitmap);
    }
}

TEST_CASE("pinned empty page reloaded with larger glyph still resets on release") {
    MemoryFiles files;
    const std::vector<std::uint8_t> boxes = text::box_font(U"A", "Boxes");
    const std::string box_bytes(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    const std::string alternate = default_font_bytes();
    files.write("fonts/churn.ttf", box_bytes);
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const text::TextLayout first = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto first_img = fonts.glyph(first.glyphs[0].face, first.glyphs[0].index, 200);
    REQUIRE(first_img.has_value());
    REQUIRE(first_img->page == 0);
    CHECK(fonts.pages().size() == 1);

    std::uint64_t pinned_inc = 0;
    {
        const text::Fonts::FramePin pin = fonts.pin_frame();
        const auto hit = fonts.glyph(first.glyphs[0].face, first.glyphs[0].index, 200);
        REQUIRE(hit.has_value());
        REQUIRE(hit->page == 0);
        pinned_inc = fonts.pages()[0].incarnation;

        files.write("fonts/churn.ttf", alternate);
        CHECK_FALSE(assets.poll().empty());
        (void)lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
        files.write("fonts/churn.ttf", box_bytes);
        CHECK_FALSE(assets.poll().empty());
        const text::TextLayout reloaded = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
        CHECK(fonts.pages()[0].incarnation == pinned_inc);

        const auto replacement =
            fonts.glyph(reloaded.glyphs[0].face, reloaded.glyphs[0].index, 320);
        REQUIRE(replacement.has_value());
        CHECK(replacement->page == 0);
        CHECK(fonts.pages()[0].incarnation == pinned_inc);
    }

    CHECK(fonts.pages()[0].incarnation != pinned_inc);
    const text::TextLayout after = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto big = fonts.glyph(after.glyphs[0].face, after.glyphs[0].index, 1000);
    REQUIRE(big.has_value());
    CHECK(big->page == 0);
    CHECK(fonts.pages().size() == 1);
}

TEST_CASE("pinned shared page reloaded with larger glyph still compacts on release") {
    MemoryFiles files;
    const std::string primary = default_font_bytes();
    const std::vector<std::uint8_t> boxes = text::box_font(U"A", "Boxes");
    const std::string box_bytes(reinterpret_cast<const char*>(boxes.data()), boxes.size());
    files.write("fonts/keep.ttf", primary);
    files.write("fonts/churn.ttf", box_bytes);
    asset::Assets assets(files.source());
    text::add_asset_types(assets);
    text::Fonts fonts(assets);

    const auto extract_bitmap = [&](const text::GlyphImage& image) {
        const text::AtlasPage& page = fonts.pages()[image.page];
        const std::size_t bpp = page.bytes_per_texel();
        std::vector<std::uint8_t> out(std::size_t{image.width} * image.height * bpp);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const std::size_t src =
                ((static_cast<std::size_t>(image.y + row) * page.width) + image.x) * bpp;
            const std::size_t dst = static_cast<std::size_t>(row) * image.width * bpp;
            std::copy_n(page.pixels.data() + src, static_cast<std::size_t>(image.width) * bpp,
                        out.data() + dst);
        }
        return out;
    };

    const text::TextLayout first = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto first_img = fonts.glyph(first.glyphs[0].face, first.glyphs[0].index, 200);
    REQUIRE(first_img.has_value());
    REQUIRE(first_img->page == 0);
    CHECK(fonts.pages().size() == 1);

    const text::TextLayout kept = lay_out(fonts, "a", {.font = "fonts/keep.ttf"});
    const std::uint32_t kept_face = kept.glyphs[0].face;
    const std::uint32_t kept_index = kept.glyphs[0].index;
    const auto kept_img = fonts.glyph(kept_face, kept_index, 16);
    REQUIRE(kept_img.has_value());
    REQUIRE(kept_img->page == 0);
    const std::vector<std::uint8_t> expected_bitmap = extract_bitmap(*kept_img);
    CHECK(kept_img->y > first_img->y);

    std::uint64_t pinned_inc = 0;
    {
        const text::Fonts::FramePin pin = fonts.pin_frame();
        const auto main_hit = fonts.glyph(kept_face, kept_index, 16);
        REQUIRE(main_hit.has_value());
        REQUIRE(main_hit->page == 0);
        pinned_inc = fonts.pages()[0].incarnation;

        files.write("fonts/churn.ttf", primary);
        CHECK_FALSE(assets.poll().empty());
        (void)lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
        files.write("fonts/churn.ttf", box_bytes);
        CHECK_FALSE(assets.poll().empty());
        const text::TextLayout reloaded = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
        CHECK(fonts.pages()[0].incarnation == pinned_inc);

        const auto replacement =
            fonts.glyph(reloaded.glyphs[0].face, reloaded.glyphs[0].index, 320);
        REQUIRE(replacement.has_value());
        CHECK(replacement->page == 0);
        CHECK(fonts.pages()[0].incarnation == pinned_inc);
        CHECK(extract_bitmap(*main_hit) == expected_bitmap);
    }

    CHECK(fonts.pages()[0].incarnation != pinned_inc);
    const auto after_compact = fonts.glyph(kept_face, kept_index, 16);
    REQUIRE(after_compact.has_value());
    REQUIRE(after_compact->page == 0);
    CHECK(after_compact->width == kept_img->width);
    CHECK(after_compact->height == kept_img->height);
    CHECK(after_compact->y != kept_img->y);
    CHECK(extract_bitmap(*after_compact) == expected_bitmap);

    const text::TextLayout after = lay_out(fonts, "A", {.font = "fonts/churn.ttf"});
    const auto big = fonts.glyph(after.glyphs[0].face, after.glyphs[0].index, 1000);
    REQUIRE(big.has_value());
    CHECK(big->page == 0);
    CHECK(fonts.pages().size() == 1);
}

TEST_CASE("failed glyph lookups are capped separately from valid glyphs") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);

    const text::TextLayout layout = lay_out(fonts, "A");
    const std::uint32_t face = layout.glyphs[0].face;
    const auto valid = fonts.glyph(face, layout.glyphs[0].index, 16);
    REQUIRE(valid.has_value());
    CHECK(fonts.glyph_count() == 1);

    for (std::uint32_t i = 0; i < 2050; ++i) {
        CHECK_FALSE(fonts.glyph(face, 0x100000U + i, 16).has_value());
    }
    CHECK(fonts.failed_glyph_count() <= 1024);
    CHECK(fonts.glyph_count() == 1);
    CHECK(fonts.glyph(face, layout.glyphs[0].index, 16).has_value());
}

TEST_CASE("bounded LRU atlas page eviction reclaims least-recently-used pages") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    fonts.set_max_pages(2);
    CHECK(fonts.max_pages() == 2);

    const auto extract_bitmap = [&](const text::GlyphImage& image) {
        const text::AtlasPage& page = fonts.pages()[image.page];
        const std::size_t bpp = page.bytes_per_texel();
        std::vector<std::uint8_t> out(std::size_t{image.width} * image.height * bpp);
        for (std::uint32_t row = 0; row < image.height; ++row) {
            const std::size_t src =
                ((static_cast<std::size_t>(image.y + row) * page.width) + image.x) * bpp;
            const std::size_t dst = static_cast<std::size_t>(row) * image.width * bpp;
            std::copy_n(page.pixels.data() + src, static_cast<std::size_t>(image.width) * bpp,
                        out.data() + dst);
        }
        return out;
    };

    const text::TextLayout layout = lay_out(fonts, "W");
    const std::uint32_t face = layout.glyphs[0].face;
    const std::uint32_t index = layout.glyphs[0].index;

    const auto page0_glyph = fonts.glyph(face, index, 900);
    REQUIRE(page0_glyph.has_value());
    CHECK(page0_glyph->page == 0);
    const std::uint64_t epoch0 = fonts.pages()[0].epoch;
    const std::uint64_t inc0 = fonts.pages()[0].incarnation;
    const text::GlyphImage saved0 = *page0_glyph;
    const std::vector<std::uint8_t> pixels0 = extract_bitmap(saved0);

    const auto page1_glyph = fonts.glyph(face, index, 901);
    REQUIRE(page1_glyph.has_value());
    CHECK(page1_glyph->page == 1);
    CHECK(fonts.pages().size() == 2);
    const std::uint64_t epoch1 = fonts.pages()[1].epoch;
    const std::uint64_t inc1 = fonts.pages()[1].incarnation;
    const text::GlyphImage saved1 = *page1_glyph;
    const std::vector<std::uint8_t> pixels1 = extract_bitmap(saved1);
    CHECK(inc0 != 0);
    CHECK(inc1 != 0);
    CHECK(inc0 != inc1);

    REQUIRE(fonts.glyph(face, index, 900).has_value());

    const auto evicted_glyph = fonts.glyph(face, index, 902);
    REQUIRE(evicted_glyph.has_value());
    CHECK(fonts.pages().size() == 2);
    CHECK(evicted_glyph->page == 1);
    CHECK(fonts.pages()[0].epoch == epoch0);
    CHECK(fonts.pages()[0].incarnation == inc0);
    CHECK(fonts.pages()[1].epoch > epoch1);
    CHECK(fonts.pages()[1].incarnation != inc1);
    CHECK(fonts.glyph_count() == 2);

    const auto reloaded = fonts.glyph(face, index, 901);
    REQUIRE(reloaded.has_value());
    CHECK(reloaded->page == 0);
    CHECK(fonts.pages()[0].epoch > epoch0);
    CHECK(fonts.pages()[0].incarnation != inc0);
    CHECK(fonts.glyph_count() == 2);
    CHECK(reloaded->width == saved1.width);
    CHECK(reloaded->height == saved1.height);
    CHECK(reloaded->left == saved1.left);
    CHECK(reloaded->top == saved1.top);
    CHECK(reloaded->scale == saved1.scale);
    CHECK(extract_bitmap(*reloaded) == pixels1);

    const auto reloaded0 = fonts.glyph(face, index, 900);
    REQUIRE(reloaded0.has_value());
    CHECK(reloaded0->width == saved0.width);
    CHECK(reloaded0->height == saved0.height);
    CHECK(reloaded0->left == saved0.left);
    CHECK(reloaded0->top == saved0.top);
    CHECK(reloaded0->scale == saved0.scale);
    CHECK(extract_bitmap(*reloaded0) == pixels0);
}

TEST_CASE("atlas page incarnations never repeat across resets or new Fonts") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    std::set<std::uint64_t> seen;
    const auto check_unique = [&](std::uint64_t inc) {
        CHECK(inc != 0);
        CHECK(seen.insert(inc).second);
    };

    std::optional<text::Fonts> slot;
    const text::Fonts* original_addr = nullptr;
    {
        text::Fonts& fonts = slot.emplace(assets);
        original_addr = &fonts;
        const text::TextLayout layout = lay_out(fonts, "W");
        const std::uint32_t face = layout.glyphs[0].face;
        const std::uint32_t idx = layout.glyphs[0].index;

        fonts.set_max_pages(2);
        REQUIRE(fonts.glyph(face, idx, 900).has_value());
        REQUIRE(fonts.glyph(face, idx, 901).has_value());
        REQUIRE(fonts.pages().size() == 2);
        check_unique(fonts.pages()[0].incarnation);
        check_unique(fonts.pages()[1].incarnation);

        fonts.set_max_pages(1);
        CHECK(fonts.pages().empty());
        REQUIRE(fonts.glyph(face, idx, 900).has_value());
        const std::uint64_t after_cap1 = fonts.pages()[0].incarnation;
        check_unique(after_cap1);

        fonts.set_max_pages(2);
        REQUIRE(fonts.glyph(face, idx, 901).has_value());
        REQUIRE(fonts.pages().size() == 2);
        CHECK(fonts.pages()[0].incarnation == after_cap1);
        check_unique(fonts.pages()[1].incarnation);

        fonts.set_max_pages(0);
        CHECK(fonts.max_pages() == 1);
        CHECK(fonts.pages().empty());
        REQUIRE(fonts.glyph(face, idx, 901).has_value());
        check_unique(fonts.pages()[0].incarnation);
    }

    text::Fonts& fresh = slot.emplace(assets);
    CHECK(&fresh == original_addr);
    const text::TextLayout layout = lay_out(fresh, "W");
    REQUIRE(fresh.glyph(layout.glyphs[0].face, layout.glyphs[0].index, 900).has_value());
    check_unique(fresh.pages()[0].incarnation);
}

TEST_CASE("FramePin prevents same-frame LRU eviction and trims overflow on outer exit") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    fonts.set_max_pages(1);

    const text::TextLayout layout = lay_out(fonts, "W");
    const std::uint32_t face = layout.glyphs[0].face;
    const std::uint32_t idx = layout.glyphs[0].index;

    std::uint64_t inc0 = 0;
    std::uint64_t inc1 = 0;
    std::vector<std::uint8_t> snap0;
    {
        const text::Fonts::FramePin outer = fonts.pin_frame();
        const auto g0 = fonts.glyph(face, idx, 900);
        REQUIRE(g0.has_value());
        CHECK(g0->page == 0);
        inc0 = fonts.pages()[0].incarnation;
        snap0 = fonts.pages()[0].pixels;
        {
            const text::Fonts::FramePin inner = fonts.pin_frame();
            const auto g1 = fonts.glyph(face, idx, 901);
            REQUIRE(g1.has_value());
            CHECK(g1->page == 1);
            inc1 = fonts.pages()[1].incarnation;
            CHECK(inc1 != inc0);
            CHECK(fonts.pages()[0].incarnation == inc0);
            CHECK(fonts.pages()[0].pixels == snap0);
        }
        CHECK(fonts.pages().size() == 2);
        CHECK(fonts.pages()[0].incarnation == inc0);
        CHECK(fonts.pages()[1].incarnation == inc1);
    }
    CHECK(fonts.pages().size() == 1);
    CHECK(fonts.pages()[0].incarnation == inc1);
}

TEST_CASE("dirty_regions_since handles multiple glyphs, folding, lagging readers, MSDF, and "
          "full fallback") {
    MemoryFiles files;
    asset::Assets assets(files.source());
    text::Fonts fonts(assets);
    fonts.set_max_pages(1);

    std::string ascii;
    for (char ch = '!'; ch <= '~'; ++ch) {
        ascii.push_back(ch);
    }
    const text::TextLayout layout = lay_out(fonts, ascii);
    REQUIRE_FALSE(layout.glyphs.empty());

    struct WriteRect {
        std::uint32_t x = 0;
        std::uint32_t y = 0;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint64_t version = 0;
    };
    std::vector<WriteRect> writes;
    std::vector<std::uint64_t> reader_versions{0};
    for (const int size : {8, 10, 12, 14}) {
        for (const text::Glyph& glyph : layout.glyphs) {
            const auto image = fonts.glyph(glyph.face, glyph.index, size);
            if (!image.has_value() || image->width == 0 || image->height == 0) {
                continue;
            }
            REQUIRE(image->page == 0);
            REQUIRE(fonts.pages().size() == 1);
            const std::uint64_t ver = fonts.pages()[0].version;
            writes.push_back({.x = image->x,
                              .y = image->y,
                              .width = image->width,
                              .height = image->height,
                              .version = ver});
            if (writes.size() == 6 || writes.size() == 100 || writes.size() == 250 ||
                writes.size() == 260) {
                reader_versions.push_back(ver);
            }
            if (writes.size() >= 300) {
                break;
            }
        }
        if (writes.size() >= 300) {
            break;
        }
    }

    REQUIRE(fonts.pages().size() == 1);
    const text::AtlasPage& page = fonts.pages()[0];
    REQUIRE(writes.size() >= 280);
    CHECK(page.version > 256);

    const auto covers = [](const text::DirtyRect& outer, const WriteRect& inner) {
        return outer.x <= inner.x && outer.y <= inner.y &&
               outer.x + outer.width >= inner.x + inner.width &&
               outer.y + outer.height >= inner.y + inner.height;
    };

    for (const std::uint64_t reader_v : reader_versions) {
        const std::vector<text::DirtyRect> regions = page.dirty_regions_since(reader_v);
        REQUIRE_FALSE(regions.empty());
        CHECK(regions.size() <= 4);
        for (const WriteRect& write : writes) {
            if (write.version <= reader_v) {
                continue;
            }
            const bool found = std::ranges::any_of(
                regions, [&](const text::DirtyRect& r) { return covers(r, write); });
            CHECK(found);
        }
    }

    text::AtlasPage msdf_page;
    msdf_page.width = 128;
    msdf_page.height = 128;
    msdf_page.msdf = true;
    msdf_page.pixels.assign(std::size_t{msdf_page.width} * msdf_page.height * 4U, 0);
    msdf_page.incarnation = 1;
    msdf_page.version = 1;
    msdf_page.dirty.push_back({.x = 0, .y = 0, .width = 100, .height = 100, .version = 1});
    CHECK(msdf_page.bytes_per_texel() == 4U);
    const std::vector<text::DirtyRect> fallback = msdf_page.dirty_regions_since(0);
    REQUIRE(fallback.size() == 1);
    CHECK(fallback[0].x == 0);
    CHECK(fallback[0].y == 0);
    CHECK(fallback[0].width == msdf_page.width);
    CHECK(fallback[0].height == msdf_page.height);
}
