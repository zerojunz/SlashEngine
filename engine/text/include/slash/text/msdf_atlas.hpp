#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::text {

struct BakedMsdfGlyph {
    std::uint32_t codepoint = 0;
    std::uint32_t glyph_index = 0;
    std::uint32_t page = 0;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float left = 0.0F;
    float top = 0.0F;
    bool operator==(const BakedMsdfGlyph&) const = default;
};

struct BakedMsdfPage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba;
    bool operator==(const BakedMsdfPage&) const = default;
};

struct BakedMsdfAtlas {
    std::string font_key;
    int msdf_size = 48;
    int msdf_pixel_range = 16;
    std::vector<BakedMsdfPage> pages;
    std::vector<BakedMsdfGlyph> glyphs;
    bool operator==(const BakedMsdfAtlas&) const = default;
};

[[nodiscard]] Result<std::string> serialize_msdf_atlas(const BakedMsdfAtlas& atlas);
[[nodiscard]] Result<BakedMsdfAtlas> deserialize_msdf_atlas(std::string_view bytes);

}
