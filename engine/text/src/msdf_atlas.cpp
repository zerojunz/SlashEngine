#include "slash/text/msdf_atlas.hpp"

#include "slash/core/sha256.hpp"

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace slash::text {
namespace {

constexpr std::array<char, 4> kMagic{'S', 'L', 'M', 'A'};
constexpr std::uint32_t kVersion = 1U;
constexpr std::size_t kHeaderSize = 4U + 4U + 8U + 64U;
constexpr std::size_t kMaxFontKeyLen = 4096U;
constexpr std::size_t kMaxPages = 1024U;
constexpr std::size_t kMaxGlyphs = 1U << 20U;
constexpr std::size_t kMinPageBytes = 8U;
constexpr std::size_t kGlyphRecordBytes = 36U;

void push_u32(std::string& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFU));
    }
}

void push_u64(std::string& out, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<char>((v >> (i * 8)) & 0xFFU));
    }
}

void push_f32(std::string& out, float v) {
    push_u32(out, std::bit_cast<std::uint32_t>(v));
}

bool read_u32(std::string_view data, std::size_t& cur, std::uint32_t& out) noexcept {
    if (cur + 4U > data.size()) {
        return false;
    }
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        v |= static_cast<std::uint32_t>(
                 static_cast<unsigned char>(data[cur + static_cast<std::size_t>(i)]))
             << (i * 8);
    }
    cur += 4U;
    out = v;
    return true;
}

bool read_u64(std::string_view data, std::size_t& cur, std::uint64_t& out) noexcept {
    if (cur + 8U > data.size()) {
        return false;
    }
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(
                 static_cast<unsigned char>(data[cur + static_cast<std::size_t>(i)]))
             << (i * 8);
    }
    cur += 8U;
    out = v;
    return true;
}

bool read_f32(std::string_view data, std::size_t& cur, float& out) noexcept {
    std::uint32_t raw = 0;
    if (!read_u32(data, cur, raw)) {
        return false;
    }
    out = std::bit_cast<float>(raw);
    return true;
}

}

Result<std::string> serialize_msdf_atlas(const BakedMsdfAtlas& atlas) {
    if (atlas.font_key.size() > kMaxFontKeyLen) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas font_key exceeds limit");
    }
    if (atlas.msdf_size <= 0 || atlas.msdf_pixel_range <= 0) {
        return make_error(ErrorCode::InvalidArgument, "invalid MSDF atlas parameters");
    }
    if (atlas.pages.size() > kMaxPages || atlas.glyphs.size() > kMaxGlyphs) {
        return make_error(ErrorCode::InvalidArgument,
                          "MSDF atlas page or glyph count exceeds limit");
    }

    std::string payload;
    push_u32(payload, static_cast<std::uint32_t>(atlas.font_key.size()));
    payload.append(atlas.font_key);
    push_u32(payload, static_cast<std::uint32_t>(atlas.msdf_size));
    push_u32(payload, static_cast<std::uint32_t>(atlas.msdf_pixel_range));
    push_u32(payload, static_cast<std::uint32_t>(atlas.pages.size()));
    for (const BakedMsdfPage& page : atlas.pages) {
        const std::uint64_t expected =
            static_cast<std::uint64_t>(page.width) * static_cast<std::uint64_t>(page.height) * 4U;
        if (page.rgba.size() != expected) {
            return make_error(ErrorCode::InvalidArgument,
                              "MSDF atlas page RGBA buffer size does not match dimensions");
        }
        push_u32(payload, page.width);
        push_u32(payload, page.height);
        payload.append(reinterpret_cast<const char*>(page.rgba.data()), page.rgba.size());
    }
    push_u32(payload, static_cast<std::uint32_t>(atlas.glyphs.size()));
    for (const BakedMsdfGlyph& g : atlas.glyphs) {
        push_u32(payload, g.codepoint);
        push_u32(payload, g.glyph_index);
        push_u32(payload, g.page);
        push_u32(payload, g.x);
        push_u32(payload, g.y);
        push_u32(payload, g.width);
        push_u32(payload, g.height);
        push_f32(payload, g.left);
        push_f32(payload, g.top);
    }

    const std::string digest = sha256_hex(payload);
    std::string out;
    out.reserve(kHeaderSize + payload.size());
    out.append(kMagic.data(), kMagic.size());
    push_u32(out, kVersion);
    push_u64(out, static_cast<std::uint64_t>(payload.size()));
    out.append(digest);
    out.append(payload);
    return out;
}

Result<BakedMsdfAtlas> deserialize_msdf_atlas(std::string_view bytes) {
    if (bytes.size() < kHeaderSize) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas container truncated");
    }
    if (std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) {
        return make_error(ErrorCode::InvalidArgument, "invalid MSDF atlas magic");
    }
    std::size_t cur = 4U;
    std::uint32_t version = 0;
    std::uint64_t payload_len = 0;
    if (!read_u32(bytes, cur, version) || !read_u64(bytes, cur, payload_len)) {
        return make_error(ErrorCode::InvalidArgument, "malformed MSDF atlas header");
    }
    if (version != kVersion) {
        return make_error(ErrorCode::InvalidArgument, "unsupported MSDF atlas version");
    }
    const std::string_view expected_digest = bytes.substr(cur, 64U);
    cur += 64U;
    if (payload_len > bytes.size() - cur || cur + payload_len != bytes.size()) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas payload size mismatch");
    }
    const std::string_view payload = bytes.substr(cur, static_cast<std::size_t>(payload_len));
    if (sha256_hex(payload) != expected_digest) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas checksum mismatch");
    }

    std::size_t pcur = 0;
    std::uint32_t key_len = 0;
    std::uint32_t msdf_size = 0;
    std::uint32_t msdf_range = 0;
    std::uint32_t page_count = 0;
    if (!read_u32(payload, pcur, key_len) || key_len > kMaxFontKeyLen ||
        key_len > payload.size() - pcur) {
        return make_error(ErrorCode::InvalidArgument, "invalid MSDF atlas font_key");
    }
    BakedMsdfAtlas atlas;
    atlas.font_key = std::string(payload.substr(pcur, key_len));
    pcur += key_len;
    if (!read_u32(payload, pcur, msdf_size) || !read_u32(payload, pcur, msdf_range) ||
        msdf_size == 0U || msdf_range == 0U ||
        msdf_size > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        msdf_range > static_cast<std::uint32_t>(std::numeric_limits<int>::max()) ||
        !read_u32(payload, pcur, page_count)) {
        return make_error(ErrorCode::InvalidArgument, "invalid MSDF atlas metadata");
    }
    atlas.msdf_size = static_cast<int>(msdf_size);
    atlas.msdf_pixel_range = static_cast<int>(msdf_range);

    if (page_count > kMaxPages || page_count > (payload.size() - pcur) / kMinPageBytes) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas page count exceeds payload");
    }
    atlas.pages.reserve(page_count);
    for (std::uint32_t i = 0; i < page_count; ++i) {
        std::uint32_t w = 0;
        std::uint32_t h = 0;
        if (!read_u32(payload, pcur, w) || !read_u32(payload, pcur, h)) {
            return make_error(ErrorCode::InvalidArgument, "truncated MSDF atlas page header");
        }
        const std::uint64_t nbytes =
            static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * 4U;
        if (nbytes > payload.size() - pcur) {
            return make_error(ErrorCode::InvalidArgument, "truncated MSDF atlas page pixels");
        }
        BakedMsdfPage page;
        page.width = w;
        page.height = h;
        page.rgba.resize(static_cast<std::size_t>(nbytes));
        if (nbytes > 0U) {
            std::memcpy(page.rgba.data(), payload.data() + pcur, static_cast<std::size_t>(nbytes));
            pcur += static_cast<std::size_t>(nbytes);
        }
        atlas.pages.push_back(std::move(page));
    }

    std::uint32_t glyph_count = 0;
    if (!read_u32(payload, pcur, glyph_count)) {
        return make_error(ErrorCode::InvalidArgument, "truncated MSDF atlas glyph count");
    }
    if (glyph_count > kMaxGlyphs || glyph_count > (payload.size() - pcur) / kGlyphRecordBytes) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas glyph count exceeds payload");
    }
    atlas.glyphs.reserve(glyph_count);
    for (std::uint32_t i = 0; i < glyph_count; ++i) {
        BakedMsdfGlyph g;
        if (!read_u32(payload, pcur, g.codepoint) || !read_u32(payload, pcur, g.glyph_index) ||
            !read_u32(payload, pcur, g.page) || !read_u32(payload, pcur, g.x) ||
            !read_u32(payload, pcur, g.y) || !read_u32(payload, pcur, g.width) ||
            !read_u32(payload, pcur, g.height) || !read_f32(payload, pcur, g.left) ||
            !read_f32(payload, pcur, g.top)) {
            return make_error(ErrorCode::InvalidArgument, "truncated MSDF atlas glyph entry");
        }
        if (g.page >= atlas.pages.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "MSDF atlas glyph references invalid page");
        }
        atlas.glyphs.push_back(g);
    }
    if (pcur != payload.size()) {
        return make_error(ErrorCode::InvalidArgument, "trailing bytes in MSDF atlas payload");
    }
    return atlas;
}

}
