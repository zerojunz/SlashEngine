#include "slash/asset/assets.hpp"
#include "slash/core/jobs.hpp"
#include "slash/text/line_break.hpp"
#include "slash/text/msdf_atlas.hpp"
#include "slash/text/text.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <limits>
#include <string>

namespace {

using namespace slash;
using namespace slash::text;

TEST_CASE("UAX #14 line breaking handles CJK, punctuation LB13/LB14, combining marks, Thai/SEA, "
          "and malformed UTF-8") {
    const std::u32string ascii = U"hello world";
    const auto ascii_ops = uax14_break_opportunities(ascii);
    REQUIRE(ascii_ops.size() == ascii.size() + 1U);
    CHECK(ascii_ops[6] == BreakAction::Allowed);
    CHECK(ascii_ops[3] == BreakAction::Prohibited);

    const std::u32string cjk = U"日本語テスト。";
    const auto cjk_ops = uax14_break_opportunities(cjk);
    CHECK(cjk_ops[1] == BreakAction::Allowed);
    CHECK(cjk_ops[2] == BreakAction::Allowed);
    CHECK(cjk_ops[6] == BreakAction::Prohibited);

    const std::u32string nbsp = U"foo\u00A0bar";
    const auto nbsp_ops = uax14_break_opportunities(nbsp);
    CHECK(nbsp_ops[3] == BreakAction::Prohibited);
    CHECK(nbsp_ops[4] == BreakAction::Prohibited);

    const std::u32string lb13 = U"Hello !";
    const auto lb13_ops = uax14_break_opportunities(lb13);
    CHECK(lb13_ops[6] == BreakAction::Prohibited);

    const std::u32string lb14 = U"( word";
    const auto lb14_ops = uax14_break_opportunities(lb14);
    CHECK(lb14_ops[2] == BreakAction::Prohibited);

    const std::u32string sp_cm = U" \u0301a";
    const auto sp_cm_ops = uax14_break_opportunities(sp_cm);
    CHECK(sp_cm_ops[1] == BreakAction::Prohibited);
    CHECK(sp_cm_ops[2] == BreakAction::Allowed);

    CHECK(may_break_uax14(U' ', U'a'));
    CHECK_FALSE(may_break_uax14(U' ', U'!'));
    CHECK_FALSE(may_break_uax14(U'(', U'a'));

    const std::u32string thai = U"สวัสดีครับผมไปตลาด";
    const auto thai_ops = uax14_break_opportunities(thai);
    bool found_thai_break = false;
    for (std::size_t i = 1U; i < thai.size(); ++i) {
        if (thai_ops[i] == BreakAction::Allowed) {
            found_thai_break = true;
            break;
        }
    }
    CHECK(found_thai_break);

    const std::string utf8_mix = "Hello 日本\xFF world";
    const auto offsets = line_break_offsets_utf8(utf8_mix);
    REQUIRE(!offsets.empty());
    CHECK(offsets.back() == utf8_mix.size());
    CHECK(std::ranges::find(offsets, static_cast<std::uint32_t>(utf8_mix.find("world"))) !=
          offsets.end());
}

TEST_CASE("OpenType features participate in shaping and ShapeKey cache separation") {
    asset::FileSource src;
    src.read = [](std::string_view) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "not found");
    };
    src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> { return std::nullopt; };
    asset::Assets assets(std::move(src));
    add_asset_types(assets);
    Fonts fonts(assets);

    LayoutOptions opt_kern;
    opt_kern.font_size = 32;
    opt_kern.features = {"+kern"};
    auto laid_kern = fonts.layout("AVAVAV ToTo", opt_kern);
    REQUIRE(laid_kern.ok());

    LayoutOptions opt_nokern = opt_kern;
    opt_nokern.features = {"-kern", "-liga", "tnum"};
    auto laid_nokern = fonts.layout("AVAVAV ToTo", opt_nokern);
    REQUIRE(laid_nokern.ok());
    CHECK(laid_nokern.value().width >= laid_kern.value().width);

    AtlasPage color_page;
    color_page.color = true;
    CHECK(color_page.bytes_per_texel() == 4U);
}

TEST_CASE("Worker-thread MSDF prewarm is bit-identical to single-thread, round-trips SLMA atlas, "
          "and rejects malformed/overflowing containers atomically") {
    const auto def_font = default_font();
    const std::string font_bytes(reinterpret_cast<const char*>(def_font.data()), def_font.size());
    const std::string font_json = R"({
        "format": 1,
        "font": "fonts/body.ttf",
        "multichannel_signed_distance_field": true,
        "msdf_size": 32,
        "msdf_pixel_range": 8
    })";

    auto make_assets = [&]() {
        asset::FileSource src;
        src.read = [font_json, font_bytes](std::string_view path) -> Result<std::string> {
            if (path == "ui.font.json") {
                return font_json;
            }
            if (path == "fonts/body.ttf") {
                return font_bytes;
            }
            return make_error(ErrorCode::NotFound, "not found");
        };
        src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> {
            return std::nullopt;
        };
        asset::Assets assets(std::move(src));
        add_asset_types(assets);
        return assets;
    };

    asset::Assets assets_single = make_assets();
    Fonts fonts_single(assets_single);
    const std::u32string charset = U"ABCDEFGH0123456789!?";
    auto baked_single = fonts_single.export_msdf_atlas("ui.font.json", charset, nullptr);
    REQUIRE(baked_single.ok());
    CHECK(baked_single.value().glyphs.size() == charset.size());
    REQUIRE(!baked_single.value().pages.empty());

    asset::Assets assets_mt = make_assets();
    Fonts fonts_mt(assets_mt);
    jobs::Pool pool(4);
    auto baked_mt = fonts_mt.export_msdf_atlas("ui.font.json", charset, &pool);
    REQUIRE(baked_mt.ok());
    CHECK(baked_mt.value() == baked_single.value());

    auto bytes = serialize_msdf_atlas(baked_mt.value());
    REQUIRE(bytes.ok());
    auto loaded = deserialize_msdf_atlas(bytes.value());
    REQUIRE(loaded.ok());
    CHECK(loaded.value() == baked_mt.value());

    std::string corrupted = bytes.value();
    corrupted.back() ^= 0x55;
    CHECK_FALSE(deserialize_msdf_atlas(corrupted).ok());

    BakedMsdfAtlas overflow_atlas = baked_mt.value();
    overflow_atlas.pages[0].width = 0x80000000U;
    overflow_atlas.pages[0].height = 0x80000000U;
    overflow_atlas.pages[0].rgba.clear();
    CHECK_FALSE(serialize_msdf_atlas(overflow_atlas).ok());

    BakedMsdfAtlas bad_glyph_atlas = baked_mt.value();
    bad_glyph_atlas.glyphs[0].x = bad_glyph_atlas.pages[0].width + 10U;
    CHECK_FALSE(serialize_msdf_atlas(bad_glyph_atlas).ok());

    asset::Assets assets_import = make_assets();
    Fonts fonts_import(assets_import);
    CHECK_FALSE(fonts_import.import_msdf_atlas(bad_glyph_atlas).ok());
    CHECK(fonts_import.pages().empty());

    auto count = fonts_import.import_msdf_atlas(loaded.value());
    REQUIRE(count.ok());
    CHECK(count.value() == charset.size());
    CHECK(fonts_import.glyph_count() == charset.size());
    CHECK(fonts_import.prewarm_msdf("ui.font.json", charset, nullptr) == 0U);
}

}
