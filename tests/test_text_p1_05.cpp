#include "slash/asset/assets.hpp"
#include "slash/core/jobs.hpp"
#include "slash/text/line_break.hpp"
#include "slash/text/msdf_atlas.hpp"
#include "slash/text/text.hpp"

#include <doctest/doctest.h>

#include <string>

namespace {

using namespace slash;
using namespace slash::text;

TEST_CASE(
    "UAX #14 line breaking handles NBSP, punctuation glue, CJK, hyphens, and Thai/SEA clusters") {
    const std::u32string nbsp = U"100\u00A0km";
    const auto nbsp_breaks = uax14_break_opportunities(nbsp);
    REQUIRE(nbsp_breaks.size() == nbsp.size() + 1U);
    CHECK(nbsp_breaks[3] == BreakAction::Prohibited);
    CHECK(nbsp_breaks[4] == BreakAction::Prohibited);

    const std::u32string punct = U"Hello, world!";
    const auto punct_breaks = uax14_break_opportunities(punct);
    CHECK(punct_breaks[5] == BreakAction::Prohibited);
    CHECK(punct_breaks[7] == BreakAction::Allowed);
    CHECK(punct_breaks[12] == BreakAction::Prohibited);

    const std::u32string cjk = U"日本語テスト。次";
    const auto cjk_breaks = uax14_break_opportunities(cjk);
    CHECK(cjk_breaks[1] == BreakAction::Allowed);
    CHECK(cjk_breaks[6] == BreakAction::Prohibited);
    CHECK(cjk_breaks[7] == BreakAction::Allowed);

    const std::u32string hyphen = U"well-known -5";
    const auto hy_breaks = uax14_break_opportunities(hyphen);
    CHECK(hy_breaks[5] == BreakAction::Allowed);
    CHECK(hy_breaks[12] == BreakAction::Prohibited);

    const std::u32string thai = U"สวัสดีครับ";
    const auto thai_breaks = uax14_break_opportunities(thai);
    bool has_internal_thai_break = false;
    for (std::size_t i = 1U; i < thai.size(); ++i) {
        if (thai_breaks[i] == BreakAction::Allowed) {
            has_internal_thai_break = true;
        }
    }
    CHECK(has_internal_thai_break);
    CHECK(thai_breaks[2] == BreakAction::Prohibited);
}

TEST_CASE("OpenType features thread through HarfBuzz shaping and shape cache key") {
    asset::FileSource src;
    src.read = [](std::string_view) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "not found");
    };
    src.stamp = [](std::string_view) -> std::optional<asset::FileStamp> { return std::nullopt; };
    asset::Assets assets(std::move(src));
    add_asset_types(assets);
    Fonts fonts(assets);

    LayoutOptions base;
    base.font_size = 24;
    auto laid_default = fonts.layout("fi fl 0123456789 AV", base);
    REQUIRE(laid_default.ok());
    CHECK(!laid_default.value().glyphs.empty());

    LayoutOptions feat = base;
    feat.features = {"-liga", "-kern", "tnum"};
    auto laid_feat = fonts.layout("fi fl 0123456789 AV", feat);
    REQUIRE(laid_feat.ok());
    CHECK(laid_feat.value().glyphs.size() >= laid_default.value().glyphs.size());
}

TEST_CASE(
    "Worker-thread MSDF prewarm is bit-identical to single-thread and round-trips SLMA atlas") {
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

    asset::Assets assets_import = make_assets();
    Fonts fonts_import(assets_import);
    auto count = fonts_import.import_msdf_atlas(loaded.value());
    REQUIRE(count.ok());
    CHECK(count.value() == charset.size());
    CHECK(fonts_import.glyph_count() == charset.size());
    CHECK(fonts_import.prewarm_msdf("ui.font.json", charset, nullptr) == 0U);
}

}
