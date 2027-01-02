// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/platform/fonts.hpp"

#include "slash/core/text.hpp"
#include "slash/platform/file.hpp"
#include "slash/text/line_break.hpp"
#include "slash/text/text.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <ft2build.h>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_OUTLINE_H
#include FT_STROKER_H
#include FT_TRUETYPE_TABLES_H

#include <SheenBidi/SheenBidi.h>
#include <hb.h>
#include <msdfgen.h>

namespace slash::text {
namespace {

bool open_face(FT_Library library, const std::string& bytes, FT_Face& face, FT_Long index = 0) {
    if (FT_New_Memory_Face(library, reinterpret_cast<const FT_Byte*>(bytes.data()),
                           static_cast<FT_Long>(bytes.size()), index, &face) != 0) {
        face = nullptr;
        return false;
    }
    if ((face->face_flags & FT_FACE_FLAG_SCALABLE) == 0) {
        FT_Done_Face(face);
        face = nullptr;
        return false;
    }
    return true;
}

constexpr std::uint32_t kPageSize = 1024;
constexpr std::size_t kShapeCacheSize = 1024;
constexpr std::size_t kMaxDirtyRects = 256;
constexpr std::size_t kMaxCoalescedRects = 4;
constexpr std::size_t kMaxFailedGlyphs = 1024;
constexpr std::uint64_t kCoalescePaddingArea = 256;
constexpr double kUnitsPerPixel = 64.0;
constexpr int kMaxFallbackDepth = 64;
constexpr std::size_t kMaxSystemFaces = 4;

std::uint64_t next_incarnation() noexcept {
    static std::atomic<std::uint64_t> counter{1};
    return counter.fetch_add(1, std::memory_order_relaxed);
}

std::uint64_t rect_area(const DirtyRect& rect) noexcept {
    return std::uint64_t{rect.width} * rect.height;
}

DirtyRect union_rect(const DirtyRect& a, const DirtyRect& b) noexcept {
    const std::uint32_t x0 = std::min(a.x, b.x);
    const std::uint32_t y0 = std::min(a.y, b.y);
    const std::uint32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const std::uint32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return {.x = x0,
            .y = y0,
            .width = x1 - x0,
            .height = y1 - y0,
            .version = std::max(a.version, b.version)};
}

void record_dirty(AtlasPage& page, std::uint32_t x, std::uint32_t y, std::uint32_t width,
                  std::uint32_t height) {
    ++page.version;
    if (width == 0 || height == 0) {
        return;
    }
    page.dirty.push_back(
        {.x = x, .y = y, .width = width, .height = height, .version = page.version});
    if (page.dirty.size() > kMaxDirtyRects) {
        constexpr std::size_t kFold = kMaxDirtyRects / 2;
        DirtyRect merged = page.dirty[0];
        for (std::size_t i = 1; i < kFold; ++i) {
            merged = union_rect(merged, page.dirty[i]);
        }
        page.dirty.erase(page.dirty.begin() + 1,
                         page.dirty.begin() + static_cast<std::ptrdiff_t>(kFold));
        page.dirty[0] = merged;
    }
}

void reset_page(AtlasPage& page, std::uint32_t width, std::uint32_t height, bool msdf, bool color,
                std::uint64_t used_tick) {
    const std::size_t bpp = (msdf || color) ? 4U : 1U;
    page.width = width;
    page.height = height;
    page.msdf = msdf;
    page.color = color;
    page.pixels.assign(static_cast<std::size_t>(width) * height * bpp, 0);
    page.version = 0;
    ++page.epoch;
    page.incarnation = next_incarnation();
    page.last_used = used_tick;
    page.dirty.clear();
    page.dirty_base = 0;
}

bool ends_with(std::string_view text, std::string_view suffix) {
    return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

char32_t char_at(std::string_view text, std::size_t i) {
    return next_utf8(text, i);
}

std::size_t previous_char(std::string_view text, std::size_t i) {
    std::size_t at = i;
    while (at > 0) {
        --at;
        if ((static_cast<unsigned char>(text[at]) & 0xC0U) != 0x80U) {
            break;
        }
    }
    return at;
}

bool is_space(char32_t c) {
    return c == U' ' || c == U'\t' || c == 0x1680U || (c >= 0x2000U && c <= 0x2006U) ||
           (c >= 0x2008U && c <= 0x200AU) || c == 0x205FU || c == 0x3000U;
}

bool is_default_ignorable(char32_t c) {
    return c == 0xADU || c == 0x34FU || c == 0x61CU || c == 0x115FU || c == 0x1160U ||
           c == 0x17B4U || c == 0x17B5U || (c >= 0x180BU && c <= 0x180FU) ||
           (c >= 0x200BU && c <= 0x200FU) || (c >= 0x202AU && c <= 0x202EU) ||
           (c >= 0x2060U && c <= 0x206FU) || c == 0x3164U || (c >= 0xFE00U && c <= 0xFE0FU) ||
           c == 0xFEFFU || c == 0xFFA0U || (c >= 0xFFF0U && c <= 0xFFF8U) ||
           (c >= 0x1BCA0U && c <= 0x1BCA3U) || (c >= 0x1D173U && c <= 0x1D17AU) ||
           (c >= 0xE0000U && c <= 0xE0FFFU);
}

bool is_graphic(char32_t c) {
    return !is_space(c) && c >= 0x20U && (c < 0x7FU || c >= 0xA0U) && !is_default_ignorable(c);
}

bool is_isolate(char32_t c) {
    return c >= 0x2066U && c <= 0x2069U;
}

bool is_glue(char32_t c) {
    return c == 0xA0U || c == 0x202FU || c == 0x2007U || c == 0x2060U || c == 0xFEFFU;
}

bool is_cjk(char32_t c) {
    return (c >= 0x2E80U && c <= 0x2FFFU) || (c >= 0x3001U && c <= 0x9FFFU) ||
           (c >= 0xAC00U && c <= 0xD7AFU) || (c >= 0xF900U && c <= 0xFAFFU) ||
           (c >= 0xFF01U && c <= 0xFFEFU) || (c >= 0x20000U && c <= 0x3FFFFU);
}

bool no_line_start(char32_t c) {
    constexpr std::u32string_view kClosing = U"!%),.:;?]}¢°’”‰′″℃、。々"
                                             U"〉》」』】〕〗〙〛〟ぁぃぅ"
                                             U"ぇぉっゃゅょゎゕゖゝゞ゠ァ"
                                             U"ィゥェォッャュョヮヵヶ・ー"
                                             U"ヽヾ！％），．：；？］｝｡"
                                             U"｣､･ｧｨｩｪｫｬｭｮｯｰ";
    return kClosing.find(c) != std::u32string_view::npos;
}

bool no_line_end(char32_t c) {
    constexpr std::u32string_view kOpening = U"([{‘“〈《「『【"
                                             U"〔〖〘〚〝（［"
                                             U"｛｢";
    return kOpening.find(c) != std::u32string_view::npos;
}

bool is_letter(char32_t c) {
    return (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z') ||
           (c >= 0xC0U && c != 0xD7U && c != 0xF7U && !is_space(c) && !is_glue(c) && !is_cjk(c));
}

bool may_break(char32_t before, char32_t after) {
    if (is_glue(before) || is_glue(after) || is_space(after)) {
        return false;
    }
    if (is_space(before) || before == 0x200BU) {
        return true;
    }
    if ((before == U'-' || before == 0x2010U || before == 0x2013U) && is_letter(after)) {
        return true;
    }
    if (is_cjk(before) || is_cjk(after)) {
        return !no_line_start(after) && !no_line_end(before);
    }
    return false;
}

std::size_t line_break_at(std::string_view text, std::size_t i) {
    const char c = text[i];
    if (c == '\r') {
        return i + 1 < text.size() && text[i + 1] == '\n' ? 2 : 1;
    }
    if (c == '\n') {
        return 1;
    }
    if (text.substr(i, 2) == "\xC2\x85") {
        return 2;
    }
    if (text.substr(i, 3) == "\xE2\x80\xA8" || text.substr(i, 3) == "\xE2\x80\xA9") {
        return 3;
    }
    return 0;
}

std::uint32_t to_u32(std::size_t value) {
    return static_cast<std::uint32_t>(value);
}

struct Face {
    std::shared_ptr<const FontData> data;
    FontSettings settings;
    std::string path;
    bool system = false;
    FT_Face ft = nullptr;
    hb_blob_t* blob = nullptr;
    hb_face_t* hb_face = nullptr;
    hb_font_t* hb_font = nullptr;
    std::map<int, FontMetrics> metrics;

    Face() = default;
    Face(const Face&) = delete;
    Face& operator=(const Face&) = delete;
    Face(Face&&) = delete;
    Face& operator=(Face&&) = delete;
    ~Face() {
        hb_font_destroy(hb_font);
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        if (ft != nullptr) {
            FT_Done_Face(ft);
        }
    }

    [[nodiscard]] bool msdf() const { return settings.multichannel_signed_distance_field; }
};

struct Source {
    asset::Handle<FontSettings> settings;
    asset::Handle<FontData> data;
    std::uint64_t settings_version = 0;
    std::uint64_t data_version = 0;
    std::uint32_t face = 0;
};

struct Shelf {
    std::uint32_t y = 0;
    std::uint32_t height = 0;
    std::uint32_t x = 0;
};

struct Run {
    std::size_t start = 0;
    std::size_t end = 0;
    std::uint8_t level = 0;
    hb_script_t script = HB_SCRIPT_COMMON;
};

struct Shaped {
    std::vector<Glyph> glyphs;
    std::vector<std::uint8_t> levels;
    std::uint8_t base = 0;
};

struct Chain {
    std::vector<std::uint32_t> faces;
    bool system = false;
};

using ShapeKey = std::tuple<std::vector<std::uint32_t>, bool, int, Direction, std::string,
                            std::vector<std::string>, std::string>;

bool supported(const std::map<std::string, bool, std::less<>>& overrides, std::string_view code) {
    if (overrides.empty() || code.empty()) {
        return true;
    }
    if (const auto found = overrides.find(code); found != overrides.end()) {
        return found->second;
    }
    if (const std::size_t dash = code.find('-'); dash != std::string_view::npos) {
        if (const auto found = overrides.find(code.substr(0, dash)); found != overrides.end()) {
            return found->second;
        }
    }
    if (const auto found = overrides.find("*"); found != overrides.end()) {
        return found->second;
    }
    return true;
}

std::string script_code(hb_script_t script) {
    std::array<char, 5> tag{};
    hb_tag_to_string(hb_script_to_iso15924_tag(script), tag.data());
    return {tag.data(), 4};
}

void align_tabs(Shaped& shaped, std::string_view text, const std::vector<float>& stops) {
    if (std::ranges::any_of(stops, [](float stop) { return stop <= 0.0F; })) {
        return;
    }
    std::size_t index = 0;
    double off = 0.0;
    const bool rtl = (shaped.base % 2U) == 1U;
    const std::size_t count = shaped.glyphs.size();
    for (std::size_t k = 0; k < count; ++k) {
        Glyph& glyph = shaped.glyphs[rtl ? count - 1 - k : k];
        if (char_at(text, glyph.cluster) == U'\t') {
            double tab_off = 0.0;
            while (tab_off <= off) {
                tab_off += stops[index];
                index = (index + 1) % stops.size();
            }
            glyph.advance = static_cast<float>(tab_off - off);
            off = 0.0;
            continue;
        }
        off += glyph.advance;
    }
}

struct Cluster {
    std::size_t first = 0;
    std::size_t last = 0;
    std::size_t start = 0;
    float advance = 0.0F;
    bool space = false;
    bool may_break_before = false;
};

struct ShapeBuilder {
    msdfgen::Shape* shape = nullptr;
    msdfgen::Contour* contour = nullptr;
    msdfgen::Point2 position;

    static msdfgen::Point2 point(const FT_Vector* v) {
        return {static_cast<double>(v->x) / kUnitsPerPixel,
                static_cast<double>(v->y) / kUnitsPerPixel};
    }
    static ShapeBuilder& of(void* user) { return *static_cast<ShapeBuilder*>(user); }
    static int move_to(const FT_Vector* to, void* user) {
        ShapeBuilder& b = of(user);
        if (b.contour == nullptr || !b.contour->edges.empty()) {
            b.contour = &b.shape->addContour();
        }
        b.position = point(to);
        return 0;
    }
    static int line_to(const FT_Vector* to, void* user) {
        ShapeBuilder& b = of(user);
        const msdfgen::Point2 end = point(to);
        if (end != b.position) {
            b.contour->addEdge(msdfgen::EdgeHolder(b.position, end));
            b.position = end;
        }
        return 0;
    }
    static int conic_to(const FT_Vector* control, const FT_Vector* to, void* user) {
        ShapeBuilder& b = of(user);
        const msdfgen::Point2 end = point(to);
        b.contour->addEdge(msdfgen::EdgeHolder(b.position, point(control), end));
        b.position = end;
        return 0;
    }
    static int cubic_to(const FT_Vector* first, const FT_Vector* second, const FT_Vector* to,
                        void* user) {
        ShapeBuilder& b = of(user);
        const msdfgen::Point2 end = point(to);
        b.contour->addEdge(msdfgen::EdgeHolder(b.position, point(first), point(second), end));
        b.position = end;
        return 0;
    }
};

std::vector<std::uint8_t> coverage(const FT_Bitmap& bitmap) {
    const std::uint32_t width = bitmap.width;
    const std::uint32_t rows = bitmap.rows;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * rows);
    const int pitch = bitmap.pitch;
    for (std::uint32_t y = 0; y < rows; ++y) {
        const unsigned char* row =
            bitmap.buffer + (static_cast<std::ptrdiff_t>(pitch) * static_cast<std::ptrdiff_t>(y));
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t value = 0;
            if (bitmap.pixel_mode == FT_PIXEL_MODE_MONO) {
                value = (row[x / 8] & (0x80U >> (x % 8))) != 0 ? 255 : 0;
            } else {
                value = row[x];
            }
            out[(static_cast<std::size_t>(y) * width) + x] = value;
        }
    }
    return out;
}

}

struct Fonts::Impl {
    asset::Assets* assets = nullptr;
    FT_Library library = nullptr;
    FT_Stroker stroker = nullptr;
    hb_buffer_t* buffer = nullptr;
    hb_language_t default_language = nullptr;
    std::vector<std::unique_ptr<Face>> faces;
    std::map<std::string, Source, std::less<>> sources;
    std::vector<AtlasPage> pages;
    std::vector<std::vector<Shelf>> shelves;
    std::vector<std::uint32_t> page_bottoms;
    std::vector<std::size_t> page_glyph_counts;
    std::vector<std::uint64_t> page_live_area;
    std::vector<std::uint64_t> page_allocated_area;
    std::vector<std::uint8_t> page_pinned;
    std::vector<std::uint8_t> page_needs_reset;
    std::vector<std::uint8_t> page_needs_compact;
    std::size_t frame_pin_depth = 0;
    std::size_t max_pages = Fonts::kDefaultMaxAtlasPages;
    std::uint64_t id = 0;
    std::uint64_t generation = 1;
    std::uint64_t shaping_generation = 1;
    std::uint64_t use_tick = 0;
    std::map<std::tuple<std::uint32_t, std::uint32_t, int, int>, std::optional<GlyphImage>> glyphs;
    std::size_t glyph_images = 0;
    std::size_t failed_glyphs = 0;
    std::map<ShapeKey, Shaped> shaped;
    bool system_fallback = true;
    std::map<std::string, std::shared_ptr<const FontData>, std::less<>> system_files;
    std::map<std::pair<std::string, int>, std::uint32_t> system_faces;
    std::map<std::tuple<char32_t, std::string, std::string>, std::optional<std::uint32_t>>
        system_lookups;

    Impl() {
        static std::atomic<std::uint64_t> next_id{1};
        id = next_id.fetch_add(1, std::memory_order_relaxed);
        FT_Init_FreeType(&library);
        FT_Stroker_New(library, &stroker);
        buffer = hb_buffer_create();
        default_language = hb_language_from_string("und", -1);
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        faces.clear();
        hb_buffer_destroy(buffer);
        FT_Stroker_Done(stroker);
        FT_Done_FreeType(library);
    }

    Result<std::unique_ptr<Face>> build_face(std::shared_ptr<const FontData> data,
                                             FontSettings settings, std::string_view path,
                                             std::string_view name, int index = 0) const {
        auto face = std::make_unique<Face>();
        face->data = std::move(data);
        face->settings = std::move(settings);
        face->path = std::string(path);
        const std::string& bytes = face->data->bytes;
        if (!open_face(library, bytes, face->ft, index)) {
            return make_error(ErrorCode::InvalidArgument,
                              std::string(name) + " is not a TrueType or OpenType font");
        }
        face->blob = hb_blob_create(bytes.data(), static_cast<unsigned int>(bytes.size()),
                                    HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        face->hb_face = hb_face_create(face->blob, static_cast<unsigned int>(index));
        face->hb_font = hb_font_create(face->hb_face);
        return face;
    }

    Result<std::uint32_t> make_face(std::shared_ptr<const FontData> data, FontSettings settings,
                                    std::string_view path, std::string_view name, int index = 0) {
        auto face = build_face(std::move(data), std::move(settings), path, name, index);
        if (!face) {
            return face.error();
        }
        faces.push_back(std::move(face).value());
        return to_u32(faces.size() - 1);
    }

    [[nodiscard]] bool is_pinned(std::uint32_t p) const noexcept {
        return frame_pin_depth > 0 && p < page_pinned.size() && page_pinned[p] != 0;
    }

    void pin_page(std::uint32_t p) noexcept {
        if (frame_pin_depth > 0 && p < page_pinned.size()) {
            page_pinned[p] = 1;
        }
    }

    void clear_pages() {
        glyphs.clear();
        glyph_images = 0;
        failed_glyphs = 0;
        pages.clear();
        shelves.clear();
        page_bottoms.clear();
        page_glyph_counts.clear();
        page_live_area.clear();
        page_allocated_area.clear();
        page_pinned.clear();
        page_needs_reset.clear();
        page_needs_compact.clear();
        ++generation;
    }

    void compact_page(std::uint32_t p) {
        if (p >= pages.size() || is_pinned(p)) {
            return;
        }
        AtlasPage& page = pages[p];
        struct EntryRef {
            GlyphImage* image = nullptr;
            std::uint32_t new_x = 0;
            std::uint32_t new_y = 0;
        };
        std::vector<EntryRef> live;
        live.reserve(page_glyph_counts[p]);
        for (auto& [key, entry] : glyphs) {
            if (entry.has_value() && entry->page == p) {
                live.push_back({.image = &(*entry)});
            }
        }
        std::ranges::sort(live, [](const EntryRef& a, const EntryRef& b) {
            if (a.image->height != b.image->height) {
                return a.image->height > b.image->height;
            }
            return a.image->width > b.image->width;
        });
        std::vector<Shelf> new_shelves;
        std::uint32_t new_bottom = 0;
        for (EntryRef& ref : live) {
            const std::uint32_t w = ref.image->width;
            const std::uint32_t h = ref.image->height;
            if (w > page.width) {
                return;
            }
            bool placed = false;
            for (Shelf& shelf : new_shelves) {
                if (shelf.height >= h && shelf.height <= h + (h / 2) + 2 &&
                    shelf.x + w <= page.width) {
                    ref.new_x = shelf.x;
                    ref.new_y = shelf.y;
                    shelf.x += w;
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                if (new_bottom + h > page.height) {
                    return;
                }
                ref.new_x = 0;
                ref.new_y = new_bottom;
                new_shelves.push_back({.y = new_bottom, .height = h, .x = w});
                new_bottom += h;
            }
        }
        const std::size_t bpp = page.bytes_per_texel();
        std::vector<std::uint8_t> new_pixels(
            static_cast<std::size_t>(page.width) * page.height * bpp, 0);
        for (const EntryRef& ref : live) {
            const GlyphImage& image = *ref.image;
            const std::size_t row_bytes = static_cast<std::size_t>(image.width) * bpp;
            for (std::uint32_t row = 0; row < image.height; ++row) {
                const std::size_t src =
                    ((static_cast<std::size_t>(image.y + row) * page.width) + image.x) * bpp;
                const std::size_t dst =
                    ((static_cast<std::size_t>(ref.new_y + row) * page.width) + ref.new_x) * bpp;
                std::copy_n(page.pixels.data() + src, row_bytes, new_pixels.data() + dst);
            }
        }
        for (const EntryRef& ref : live) {
            ref.image->x = ref.new_x;
            ref.image->y = ref.new_y;
        }
        page.pixels = std::move(new_pixels);
        page.version = 0;
        ++page.epoch;
        page.incarnation = next_incarnation();
        page.dirty.clear();
        page.dirty_base = 0;
        record_dirty(page, 0, 0, page.width, page.height);
        shelves[p] = std::move(new_shelves);
        page_bottoms[p] = new_bottom;
        page_allocated_area[p] = page_live_area[p];
        page_needs_reset[p] = 0;
        page_needs_compact[p] = 0;
    }

    void flush_deferred_page_ops() {
        bool changed = false;
        for (std::uint32_t p = 0; p < pages.size(); ++p) {
            const bool want_reset = p < page_needs_reset.size() && page_needs_reset[p] != 0;
            const bool want_compact = p < page_needs_compact.size() && page_needs_compact[p] != 0;
            if (p < page_needs_reset.size()) {
                page_needs_reset[p] = 0;
            }
            if (p < page_needs_compact.size()) {
                page_needs_compact[p] = 0;
            }
            if ((want_reset || want_compact) && page_glyph_counts[p] == 0) {
                reset_page(pages[p], pages[p].width, pages[p].height, pages[p].msdf, pages[p].color,
                           0);
                shelves[p].clear();
                page_bottoms[p] = 0;
                page_live_area[p] = 0;
                page_allocated_area[p] = 0;
                changed = true;
            } else if ((want_compact || want_reset) && page_glyph_counts[p] > 0 &&
                       page_allocated_area[p] > page_live_area[p]) {
                const std::uint64_t before = pages[p].incarnation;
                compact_page(p);
                if (pages[p].incarnation != before) {
                    changed = true;
                }
            }
        }
        if (changed) {
            ++generation;
        }
    }

    void purge_face(std::uint32_t face_id) {
        std::vector<bool> touched(pages.size(), false);
        for (auto it = glyphs.begin(); it != glyphs.end();) {
            if (std::get<0>(it->first) == face_id) {
                if (const std::optional<GlyphImage>& entry = it->second; entry.has_value()) {
                    const std::uint32_t p = entry->page;
                    const std::uint64_t area = std::uint64_t{entry->width} * entry->height;
                    if (p < page_glyph_counts.size() && page_glyph_counts[p] > 0) {
                        --page_glyph_counts[p];
                        touched[p] = true;
                    }
                    if (p < page_live_area.size()) {
                        page_live_area[p] =
                            page_live_area[p] >= area ? page_live_area[p] - area : 0;
                    }
                    if (glyph_images > 0) {
                        --glyph_images;
                    }
                } else if (failed_glyphs > 0) {
                    --failed_glyphs;
                }
                it = glyphs.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = shaped.begin(); it != shaped.end();) {
            const auto& chain_faces = std::get<0>(it->first);
            if (std::ranges::find(chain_faces, face_id) != chain_faces.end()) {
                it = shaped.erase(it);
            } else {
                ++it;
            }
        }
        for (std::uint32_t p = 0; p < pages.size(); ++p) {
            const bool empty =
                page_glyph_counts[p] == 0 && (pages[p].version != 0 || !shelves[p].empty());
            const bool fragmented =
                touched[p] && page_glyph_counts[p] > 0 &&
                page_allocated_area[p] > page_live_area[p] &&
                (page_bottoms[p] >= pages[p].height / 2 ||
                 page_allocated_area[p] - page_live_area[p] >= page_live_area[p]);
            if (is_pinned(p)) {
                if (empty) {
                    page_needs_reset[p] = 1;
                    page_needs_compact[p] = 0;
                } else if (fragmented) {
                    page_needs_compact[p] = 1;
                }
                continue;
            }
            if (empty) {
                reset_page(pages[p], pages[p].width, pages[p].height, pages[p].msdf, pages[p].color,
                           use_tick);
                shelves[p].clear();
                page_bottoms[p] = 0;
                page_live_area[p] = 0;
                page_allocated_area[p] = 0;
                page_needs_reset[p] = 0;
                page_needs_compact[p] = 0;
            } else if (fragmented) {
                compact_page(p);
            }
        }
        ++generation;
    }

    void evict_page_without_gen(std::uint32_t victim) {
        for (auto it = glyphs.begin(); it != glyphs.end();) {
            const std::optional<GlyphImage>& entry = it->second;
            if (entry.has_value() && entry->page == victim) {
                if (glyph_images > 0) {
                    --glyph_images;
                }
                it = glyphs.erase(it);
            } else {
                ++it;
            }
        }
        page_glyph_counts[victim] = 0;
        page_live_area[victim] = 0;
        page_allocated_area[victim] = 0;
        shelves[victim].clear();
        page_bottoms[victim] = 0;
        page_needs_reset[victim] = 0;
        page_needs_compact[victim] = 0;
    }

    void evict_page(std::uint32_t victim) {
        evict_page_without_gen(victim);
        ++generation;
    }

    void trim_overflow_pages() {
        bool trimmed = false;
        while (pages.size() > max_pages) {
            std::uint32_t victim = 0;
            for (std::uint32_t p = 1; p < pages.size(); ++p) {
                if (pages[p].last_used < pages[victim].last_used) {
                    victim = p;
                }
            }
            evict_page_without_gen(victim);
            for (auto& [key, entry] : glyphs) {
                if (entry.has_value() && entry->page > victim) {
                    --entry->page;
                }
            }
            const auto off = static_cast<std::ptrdiff_t>(victim);
            pages.erase(pages.begin() + off);
            shelves.erase(shelves.begin() + off);
            page_bottoms.erase(page_bottoms.begin() + off);
            page_glyph_counts.erase(page_glyph_counts.begin() + off);
            page_live_area.erase(page_live_area.begin() + off);
            page_allocated_area.erase(page_allocated_area.begin() + off);
            page_pinned.erase(page_pinned.begin() + off);
            page_needs_reset.erase(page_needs_reset.begin() + off);
            page_needs_compact.erase(page_needs_compact.begin() + off);
            trimmed = true;
        }
        if (trimmed) {
            ++generation;
        }
    }

    Result<std::uint32_t> face_for(std::string_view path) {
        if (path.empty()) {
            auto found = sources.find(path);
            if (found != sources.end()) {
                return found->second.face;
            }
            const std::span<const std::uint8_t> bytes = default_font();
            auto data = std::make_shared<const FontData>(
                FontData{std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size())});
            auto face = make_face(std::move(data), {}, "", "the default font");
            if (!face) {
                return face.error();
            }
            Source source;
            source.face = face.value();
            sources.emplace(std::string(), std::move(source));
            return face;
        }
        if (!is_font_path(path)) {
            return make_error(ErrorCode::InvalidArgument,
                              "\"" + std::string(path) +
                                  "\" is not a .ttf, .otf or .font.json file");
        }
        Source source;
        FontSettings settings;
        std::string data_path(path);
        if (ends_with(path, kFontSuffix)) {
            auto loaded = assets->load<FontSettings>(path);
            if (!loaded) {
                return loaded.error();
            }
            source.settings = std::move(loaded).value();
            source.settings_version = source.settings.version();
            settings = *source.settings;
            data_path = settings.font;
        }
        auto data = assets->load<FontData>(data_path);
        if (!data) {
            return data.error();
        }
        source.data = std::move(data).value();
        source.data_version = source.data.version();
        auto found = sources.find(path);
        if (found != sources.end() && found->second.settings_version == source.settings_version &&
            found->second.data_version == source.data_version &&
            found->second.data.path() == source.data.path()) {
            return found->second.face;
        }
        if (found != sources.end()) {
            auto rebuilt =
                build_face(source.data.share(), std::move(settings), data_path, data_path);
            if (!rebuilt) {
                return rebuilt.error();
            }
            const std::uint32_t slot = found->second.face;
            faces[slot] = std::move(rebuilt).value();
            purge_face(slot);
            shaped.clear();
            ++shaping_generation;
            source.face = slot;
            found->second = std::move(source);
            return slot;
        }
        auto face = make_face(source.data.share(), std::move(settings), data_path, data_path);
        if (!face) {
            return face.error();
        }
        source.face = face.value();
        sources.insert_or_assign(std::string(path), std::move(source));
        return face;
    }

    void set_size(Face& face, int size) const {
        FT_Set_Pixel_Sizes(face.ft, 0, static_cast<FT_UInt>(size));
    }

    FontMetrics metrics(Face& face, int size) const {
        const auto found = face.metrics.find(size);
        if (found != face.metrics.end()) {
            return found->second;
        }
        const int at = face.msdf() ? face.settings.msdf_size : size;
        set_size(face, at);
        const double scale = face.msdf() ? static_cast<double>(size) / at : 1.0;
        const FT_Size_Metrics& m = face.ft->size->metrics;
        const FontMetrics out{
            .ascent = static_cast<float>(static_cast<double>(m.ascender) / kUnitsPerPixel * scale),
            .descent =
                static_cast<float>(static_cast<double>(-m.descender) / kUnitsPerPixel * scale)};
        face.metrics.emplace(size, out);
        return out;
    }

    Result<void> add_to_chain(Chain& chain, std::string_view path, std::string_view listed_by,
                              std::vector<std::string>& visited, int depth) {
        if (std::ranges::find(visited, path) != visited.end()) {
            return {};
        }
        visited.emplace_back(path);
        auto face = face_for(path);
        if (!face) {
            if (listed_by.empty()) {
                return face.error();
            }
            return make_error(face.error().code, "fallback " + std::string(path) + " of " +
                                                     std::string(listed_by) + ": " +
                                                     face.error().message);
        }
        if (std::ranges::find(chain.faces, face.value()) == chain.faces.end()) {
            chain.faces.push_back(face.value());
        }
        if (depth >= kMaxFallbackDepth) {
            return {};
        }
        const std::vector<std::string> fallbacks = faces[face.value()]->settings.fallbacks;
        for (const std::string& fallback : fallbacks) {
            if (auto added = add_to_chain(chain, fallback, path, visited, depth + 1); !added) {
                return added.error();
            }
        }
        return {};
    }

    Result<Chain> chain_for(std::string_view path) {
        Chain chain;
        std::vector<std::string> visited;
        if (auto added = add_to_chain(chain, path, "", visited, 0); !added) {
            return added.error();
        }
        chain.system = system_fallback && faces[chain.faces[0]]->settings.allow_system_fallback;
        return chain;
    }

    [[nodiscard]] std::vector<std::uint32_t> ordered(const Chain& chain, std::string_view script,
                                                     std::string_view language) const {
        std::vector<std::uint32_t> out{chain.faces[0]};
        const auto priority = [&](const Face& face) {
            if (!supported(face.settings.script_support, script)) {
                return 2;
            }
            return supported(face.settings.language_support, language) ? 0 : 1;
        };
        for (int level = 0; level <= 2; ++level) {
            for (std::size_t i = 1; i < chain.faces.size(); ++i) {
                if (priority(*faces[chain.faces[i]]) == level) {
                    out.push_back(chain.faces[i]);
                }
            }
        }
        return out;
    }

    std::shared_ptr<const FontData> system_file(const std::string& path) {
        if (const auto found = system_files.find(path); found != system_files.end()) {
            return found->second;
        }
        std::shared_ptr<const FontData> data;
        if (auto bytes = platform::read_file(path)) {
            data = std::make_shared<const FontData>(FontData{std::move(bytes).value()});
        }
        system_files.emplace(path, data);
        return data;
    }

    std::optional<std::uint32_t> system_face_in(const std::string& path, char32_t character) {
        const std::shared_ptr<const FontData> data = system_file(path);
        if (!data) {
            return std::nullopt;
        }
        FT_Face probe = nullptr;
        if (FT_New_Memory_Face(library, reinterpret_cast<const FT_Byte*>(data->bytes.data()),
                               static_cast<FT_Long>(data->bytes.size()), -1, &probe) != 0) {
            return std::nullopt;
        }
        const FT_Long count = probe->num_faces;
        FT_Done_Face(probe);
        int best = -1;
        int best_score = -1;
        for (FT_Long index = 0; index < count; ++index) {
            FT_Face face = nullptr;
            if (!open_face(library, data->bytes, face, index)) {
                continue;
            }
            if (FT_Get_Char_Index(face, character) != 0) {
                const auto* os2 = static_cast<const TT_OS2*>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
                const int weight = os2 != nullptr ? static_cast<int>(os2->usWeightClass) : 400;
                int score = 20 - (std::abs(weight - 400) / 50);
                if ((face->style_flags & FT_STYLE_FLAG_ITALIC) == 0) {
                    score += 30;
                }
                if (score > best_score) {
                    best_score = score;
                    best = static_cast<int>(index);
                }
            }
            FT_Done_Face(face);
        }
        if (best < 0) {
            return std::nullopt;
        }
        const auto key = std::make_pair(path, best);
        if (const auto found = system_faces.find(key); found != system_faces.end()) {
            return found->second;
        }
        auto face = make_face(data, {}, path, path, best);
        if (!face) {
            return std::nullopt;
        }
        faces[face.value()]->system = true;
        system_faces.emplace(key, face.value());
        return face.value();
    }

    std::optional<std::uint32_t> system_face(char32_t character, const std::string& language,
                                             const std::string& script) {
        const auto key = std::make_tuple(character, language, script);
        if (const auto found = system_lookups.find(key); found != system_lookups.end()) {
            return found->second;
        }
        std::string utf8;
        append_utf8(utf8, character);
        std::optional<std::uint32_t> out;
        for (const std::string& path : platform::system_fonts_for(utf8, language, script)) {
            out = system_face_in(path, character);
            if (out) {
                break;
            }
        }
        system_lookups.emplace(key, out);
        return out;
    }

    std::vector<Glyph> shape_with(std::uint32_t face_id, int size, std::string_view text,
                                  std::size_t start, std::size_t end, bool rtl, hb_script_t script,
                                  hb_language_t lang,
                                  const std::vector<hb_feature_t>& features = {}) {
        const Face& face = *faces[face_id];
        const bool round = !face.msdf();
        hb_font_set_scale(face.hb_font, size * 64, size * 64);
        hb_buffer_clear_contents(buffer);
        hb_buffer_add_utf8(buffer, text.data(), static_cast<int>(text.size()),
                           static_cast<unsigned int>(start), static_cast<int>(end - start));
        hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
        hb_buffer_set_script(buffer, script);
        hb_buffer_set_language(buffer, lang);
        unsigned int flags = HB_BUFFER_FLAG_DEFAULT;
        if (start == 0) {
            flags |= HB_BUFFER_FLAG_BOT;
        }
        if (end == text.size()) {
            flags |= HB_BUFFER_FLAG_EOT;
        }
        // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange): HarfBuzz's flags combine.
        hb_buffer_set_flags(buffer, static_cast<hb_buffer_flags_t>(flags));
        hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
        hb_shape(face.hb_font, buffer, features.empty() ? nullptr : features.data(),
                 static_cast<unsigned int>(features.size()));
        unsigned int count = 0;
        const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(buffer, &count);
        const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(buffer, &count);
        const auto pixels = [round](hb_position_t value) {
            const double exact = static_cast<double>(value) / kUnitsPerPixel;
            return static_cast<float>(round ? std::round(exact) : exact);
        };
        std::vector<Glyph> out;
        out.reserve(count);
        for (unsigned int i = 0; i < count; ++i) {
            Glyph glyph;
            glyph.face = face_id;
            glyph.index = infos[i].codepoint;
            glyph.cluster = infos[i].cluster;
            glyph.x = pixels(positions[i].x_offset);
            glyph.y = -pixels(positions[i].y_offset);
            glyph.advance = pixels(positions[i].x_advance);
            glyph.space = is_space(char_at(text, infos[i].cluster));
            glyph.rtl = rtl;
            out.push_back(glyph);
        }
        if (rtl) {
            std::ranges::reverse(out);
        }
        return out;
    }

    struct RunContext {
        std::string_view text;
        int size = 0;
        bool rtl = false;
        hb_script_t script = HB_SCRIPT_COMMON;
        hb_language_t lang = nullptr;
        std::string language;
        std::string script_code;
        std::vector<std::uint32_t> fonts;
        bool system = false;
        std::vector<std::uint32_t> tried;
        std::vector<hb_feature_t> features;
    };

    void shape_run(std::vector<Glyph>& out, RunContext& run, std::size_t start, std::size_t end,
                   std::size_t index) {
        std::optional<std::uint32_t> face;
        if (index < run.fonts.size()) {
            face = run.fonts[index];
        } else if (run.system && index < run.fonts.size() + kMaxSystemFaces) {
            face = system_face(char_at(run.text, start), run.language, run.script_code);
            if (face && std::ranges::find(run.tried, *face) != run.tried.end()) {
                face.reset();
            }
        }
        if (!face) {
            std::vector<Glyph> boxes = shape_with(run.fonts[0], run.size, run.text, start, end,
                                                  run.rtl, run.script, run.lang, run.features);
            out.insert(out.end(), boxes.begin(), boxes.end());
            return;
        }
        run.tried.push_back(*face);
        const std::vector<Glyph> shaped_glyphs = shape_with(
            *face, run.size, run.text, start, end, run.rtl, run.script, run.lang, run.features);
        std::optional<std::size_t> failed;
        std::size_t g = 0;
        while (g < shaped_glyphs.size()) {
            std::size_t next = g;
            bool valid = true;
            while (next < shaped_glyphs.size() &&
                   shaped_glyphs[next].cluster == shaped_glyphs[g].cluster) {
                valid = valid && shaped_glyphs[next].index != 0;
                ++next;
            }
            valid = valid || !is_graphic(char_at(run.text, shaped_glyphs[g].cluster));
            if (!valid) {
                if (!failed) {
                    failed = shaped_glyphs[g].cluster;
                }
            } else {
                if (failed) {
                    shape_run(out, run, *failed, shaped_glyphs[g].cluster, index + 1);
                    failed.reset();
                }
                out.insert(out.end(), shaped_glyphs.begin() + static_cast<std::ptrdiff_t>(g),
                           shaped_glyphs.begin() + static_cast<std::ptrdiff_t>(next));
            }
            g = next;
        }
        if (failed) {
            shape_run(out, run, *failed, end, index + 1);
        }
        run.tried.pop_back();
    }

    static std::pair<std::vector<std::uint8_t>, std::uint8_t> bidi_levels(std::string_view text,
                                                                          Direction direction) {
        SBLevel request = SBLevelDefaultLTR;
        if (direction == Direction::Ltr) {
            request = 0;
        } else if (direction == Direction::Rtl) {
            request = 1;
        }
        const std::uint8_t fallback = direction == Direction::Rtl ? 1 : 0;
        std::vector<std::uint8_t> levels(text.size(), fallback);
        std::optional<std::uint8_t> base;
        const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
        SBAlgorithmRef algorithm = SBAlgorithmCreate(&sequence);
        std::size_t offset = 0;
        while (algorithm != nullptr && offset < text.size()) {
            SBParagraphRef paragraph =
                SBAlgorithmCreateParagraph(algorithm, offset, text.size() - offset, request);
            if (paragraph == nullptr) {
                break;
            }
            const std::size_t length = SBParagraphGetLength(paragraph);
            const SBLevel* resolved = SBParagraphGetLevelsPtr(paragraph);
            std::copy_n(resolved, length, levels.begin() + static_cast<std::ptrdiff_t>(offset));
            if (!base) {
                base = SBParagraphGetBaseLevel(paragraph);
            }
            SBParagraphRelease(paragraph);
            offset += std::max<std::size_t>(length, 1);
        }
        if (algorithm != nullptr) {
            SBAlgorithmRelease(algorithm);
        }
        return {std::move(levels), base.value_or(fallback)};
    }

    static std::vector<Run> runs_of(std::string_view text,
                                    const std::vector<std::uint8_t>& levels) {
        std::vector<Run> scripts;
        const SBCodepointSequence sequence{SBStringEncodingUTF8, text.data(), text.size()};
        SBScriptLocatorRef locator = SBScriptLocatorCreate();
        SBScriptLocatorLoadCodepoints(locator, &sequence);
        const SBScriptAgent* agent = SBScriptLocatorGetAgent(locator);
        while (SBScriptLocatorMoveNext(locator) != 0) {
            const hb_script_t script =
                hb_script_from_iso15924_tag(SBScriptGetUnicodeTag(agent->script));
            scripts.push_back({.start = agent->offset,
                               .end = agent->offset + agent->length,
                               .level = 0,
                               .script = script == HB_SCRIPT_INVALID ||
                                                 script == HB_SCRIPT_UNKNOWN ||
                                                 script == HB_SCRIPT_INHERITED
                                             ? HB_SCRIPT_COMMON
                                             : script});
        }
        SBScriptLocatorRelease(locator);
        std::vector<Run> out;
        for (const Run& script : scripts) {
            std::size_t start = script.start;
            for (std::size_t i = script.start + 1; i <= script.end; ++i) {
                if (i == script.end || levels[i] != levels[start]) {
                    out.push_back({.start = start,
                                   .end = i,
                                   .level = levels[start],
                                   .script = script.script});
                    start = i;
                }
            }
        }
        return out;
    }

    const Shaped& shape(const Chain& chain, int size, std::string_view text,
                        const LayoutOptions& options) {
        ShapeKey key{chain.faces,      chain.system,     size, options.direction, options.language,
                     options.features, std::string(text)};
        if (const auto found = shaped.find(key); found != shaped.end()) {
            return found->second;
        }
        std::vector<hb_feature_t> parsed_features;
        parsed_features.reserve(options.features.size());
        for (const std::string& spec : options.features) {
            hb_feature_t feat{};
            if (hb_feature_from_string(spec.c_str(), static_cast<int>(spec.size()), &feat) != 0) {
                parsed_features.push_back(feat);
            }
        }
        Shaped out;
        auto [levels, base] = bidi_levels(text, options.direction);
        out.levels = std::move(levels);
        out.base = base;
        const hb_language_t lang = options.language.empty()
                                       ? default_language
                                       : hb_language_from_string(options.language.c_str(), -1);
        for (const Run& each : runs_of(text, out.levels)) {
            RunContext run;
            run.text = text;
            run.size = size;
            run.rtl = (each.level % 2U) == 1U;
            run.script = each.script;
            run.lang = lang;
            run.language = options.language;
            run.script_code = script_code(each.script);
            run.fonts = ordered(chain, run.script_code, options.language);
            run.system = chain.system;
            run.features = parsed_features;
            shape_run(out.glyphs, run, each.start, each.end, 0);
        }
        if (shaped.size() >= kShapeCacheSize) {
            shaped.clear();
        }
        return shaped.emplace(std::move(key), std::move(out)).first->second;
    }

    std::vector<Glyph> shape_plain(std::uint32_t face_id, int size, std::string_view text) {
        return shape_with(face_id, size, text, 0, text.size(), false, HB_SCRIPT_COMMON,
                          default_language);
    }
    static void break_lines(TextLayout& layout, std::string_view text, std::size_t offset,
                            const std::vector<Glyph>& glyphs, bool rtl,
                            const LayoutOptions& options) {
        std::vector<Cluster> clusters;
        for (std::size_t i = 0; i < glyphs.size(); ++i) {
            if (clusters.empty() || glyphs[i].cluster != glyphs[clusters.back().first].cluster) {
                clusters.push_back({.first = i,
                                    .last = i,
                                    .start = glyphs[i].cluster,
                                    .advance = 0.0F,
                                    .space = glyphs[i].space,
                                    .may_break_before = false});
            }
            clusters.back().last = i + 1;
            clusters.back().advance += glyphs[i].advance;
        }
        const std::vector<std::uint32_t> uax14_breaks = line_break_offsets_utf8(text);
        for (std::size_t k = 1; k < clusters.size(); ++k) {
            const char32_t after = char_at(text, clusters[k].start);
            if (options.autowrap == Autowrap::Arbitrary) {
                clusters[k].may_break_before = !is_space(after);
            } else {
                const bool uax = std::ranges::binary_search(uax14_breaks, clusters[k].start);
                const char32_t before = char_at(text, previous_char(text, clusters[k].start));
                clusters[k].may_break_before = uax || may_break(before, after);
            }
        }

        const auto emit = [&](std::size_t from, std::size_t to, bool paragraph_end) {
            Line line;
            line.first = to_u32(layout.glyphs.size());
            line.start = to_u32(offset + (from < clusters.size() ? clusters[from].start : 0));
            line.end = to_u32(offset + (to < clusters.size() ? clusters[to].start : text.size()));
            line.paragraph_end = paragraph_end;
            line.rtl = rtl;
            float width = 0.0F;
            float trailing = 0.0F;
            for (std::size_t k = from; k < to; ++k) {
                for (std::size_t g = clusters[k].first; g < clusters[k].last; ++g) {
                    Glyph glyph = glyphs[g];
                    glyph.cluster += to_u32(offset);
                    layout.glyphs.push_back(glyph);
                }
                width += clusters[k].advance;
                trailing = clusters[k].space ? trailing + clusters[k].advance : 0.0F;
            }
            line.count = to_u32(layout.glyphs.size()) - line.first;
            line.width = width - trailing;
            layout.lines.push_back(line);
        };

        const bool wrap = options.autowrap != Autowrap::Off && options.width > 0.0F;
        std::size_t start = 0;
        float width = 0.0F;
        std::size_t last_break = 0;
        std::size_t k = 0;
        while (k < clusters.size()) {
            const Cluster& cluster = clusters[k];
            if (k > start && cluster.may_break_before) {
                last_break = k;
            }
            if (wrap && !cluster.space && k > start && width + cluster.advance > options.width) {
                std::size_t at = 0;
                if (options.autowrap != Autowrap::Arbitrary && last_break > start) {
                    at = last_break;
                } else if (options.autowrap != Autowrap::Word) {
                    at = k;
                }
                if (at > start) {
                    emit(start, at, false);
                    start = at;
                    last_break = 0;
                    width = 0.0F;
                    for (std::size_t j = start; j < k; ++j) {
                        width += clusters[j].advance;
                    }
                    continue;
                }
            }
            width += cluster.advance;
            ++k;
        }
        emit(start, clusters.size(), true);
    }

    static void place(TextLayout& layout, const Line& line, std::string_view text,
                      std::size_t offset, const Shaped& shaped) {
        const auto begin = layout.glyphs.begin() + line.first;
        std::vector<std::uint8_t> levels(line.count);
        for (std::uint32_t g = 0; g < line.count; ++g) {
            levels[g] = shaped.levels[layout.glyphs[line.first + g].cluster - offset];
        }
        bool trailing = true;
        for (std::uint32_t g = line.count; g-- > 0;) {
            const char32_t c = char_at(text, layout.glyphs[line.first + g].cluster - offset);
            if (c == U'\t') {
                levels[g] = shaped.base;
                trailing = true;
            } else if (trailing && (is_space(c) || is_isolate(c))) {
                levels[g] = shaped.base;
            } else {
                trailing = false;
            }
        }
        float hanging = 0.0F;
        for (std::uint32_t g = line.count; g > 0 && layout.glyphs[line.first + g - 1].space; --g) {
            hanging += layout.glyphs[line.first + g - 1].advance;
        }
        std::uint8_t highest = 0;
        std::uint8_t lowest_odd = 0xFF;
        for (const std::uint8_t level : levels) {
            highest = std::max(highest, level);
            if ((level % 2U) == 1U) {
                lowest_odd = std::min(lowest_odd, level);
            }
        }
        for (int level = highest; level >= lowest_odd && level > 0; --level) {
            std::uint32_t g = 0;
            while (g < line.count) {
                if (levels[g] < level) {
                    ++g;
                    continue;
                }
                std::uint32_t end = g;
                while (end < line.count && levels[end] >= level) {
                    ++end;
                }
                std::reverse(begin + g, begin + end);
                std::reverse(levels.begin() + g, levels.begin() + end);
                g = end;
            }
        }
        float pen = line.rtl ? -hanging : 0.0F;
        for (auto glyph = begin; glyph != begin + line.count; ++glyph) {
            const float x_offset = glyph->x;
            glyph->x = pen + x_offset;
            pen += glyph->advance;
        }
    }

    std::pair<std::uint32_t, Shelf> allocate(std::uint32_t w, std::uint32_t h, bool msdf,
                                             bool color = false) {
        const std::uint32_t needed_w = std::max(kPageSize, ((w + 255U) / 256U) * 256U);
        const std::uint32_t needed_h = std::max(kPageSize, ((h + 255U) / 256U) * 256U);
        const std::uint64_t area = std::uint64_t{w} * h;
        for (std::uint32_t p = 0; p < pages.size(); ++p) {
            AtlasPage& page = pages[p];
            if (page.msdf != msdf || page.color != color || w > page.width) {
                continue;
            }
            for (Shelf& shelf : shelves[p]) {
                if (shelf.height >= h && shelf.height <= h + (h / 2) + 2 &&
                    shelf.x + w <= page.width) {
                    const Shelf at{.y = shelf.y, .height = h, .x = shelf.x};
                    shelf.x += w;
                    page.last_used = ++use_tick;
                    page_allocated_area[p] += area;
                    pin_page(p);
                    return {p, at};
                }
            }
            if (page_bottoms[p] + h <= page.height) {
                const Shelf at{.y = page_bottoms[p], .height = h, .x = 0};
                shelves[p].push_back({.y = page_bottoms[p], .height = h, .x = w});
                page_bottoms[p] += h;
                page.last_used = ++use_tick;
                page_allocated_area[p] += area;
                pin_page(p);
                return {p, at};
            }
        }
        for (std::uint32_t p = 0; p < pages.size(); ++p) {
            if (page_glyph_counts[p] == 0 && !is_pinned(p)) {
                AtlasPage& page = pages[p];
                if (page.msdf != msdf || page.color != color || page.width < needed_w ||
                    page.height < needed_h) {
                    reset_page(page, needed_w, needed_h, msdf, color, ++use_tick);
                } else {
                    page.last_used = ++use_tick;
                }
                shelves[p] = {{.y = 0, .height = h, .x = w}};
                page_bottoms[p] = h;
                page_live_area[p] = 0;
                page_allocated_area[p] = area;
                page_needs_reset[p] = 0;
                page_needs_compact[p] = 0;
                pin_page(p);
                return {p, Shelf{.y = 0, .height = h, .x = 0}};
            }
        }
        if (pages.size() >= max_pages && !pages.empty()) {
            std::uint32_t victim = 0;
            bool found_victim = false;
            for (std::uint32_t p = 0; p < pages.size(); ++p) {
                if (is_pinned(p)) {
                    continue;
                }
                if (!found_victim || pages[p].last_used < pages[victim].last_used) {
                    victim = p;
                    found_victim = true;
                }
            }
            if (found_victim) {
                evict_page(victim);
                reset_page(pages[victim], needed_w, needed_h, msdf, color, ++use_tick);
                shelves[victim] = {{.y = 0, .height = h, .x = w}};
                page_bottoms[victim] = h;
                page_live_area[victim] = 0;
                page_allocated_area[victim] = area;
                page_needs_reset[victim] = 0;
                page_needs_compact[victim] = 0;
                pin_page(victim);
                return {victim, Shelf{.y = 0, .height = h, .x = 0}};
            }
        }
        AtlasPage page;
        const std::size_t bpp = (msdf || color) ? 4U : 1U;
        page.width = needed_w;
        page.height = needed_h;
        page.pixels.assign(static_cast<std::size_t>(page.width) * page.height * bpp, 0);
        page.epoch = 1;
        page.incarnation = next_incarnation();
        page.last_used = ++use_tick;
        page.msdf = msdf;
        page.color = color;
        pages.push_back(std::move(page));
        shelves.push_back({{.y = 0, .height = h, .x = w}});
        page_bottoms.push_back(h);
        page_glyph_counts.push_back(0);
        page_live_area.push_back(0);
        page_allocated_area.push_back(area);
        page_pinned.push_back(frame_pin_depth > 0 ? 1 : 0);
        page_needs_reset.push_back(0);
        page_needs_compact.push_back(0);
        return {to_u32(pages.size() - 1), Shelf{.y = 0, .height = h, .x = 0}};
    }

    GlyphImage put_coverage(const std::vector<std::uint8_t>& alpha, std::uint32_t width,
                            std::uint32_t rows, int left, int top) {
        const std::uint32_t w = width + 2;
        const std::uint32_t h = rows + 2;
        const auto [p, at] = allocate(w, h, false);
        AtlasPage& page = pages[p];
        for (std::uint32_t y = 0; y < rows; ++y) {
            const std::size_t dst =
                (static_cast<std::size_t>(at.y + 1 + y) * page.width) + at.x + 1;
            const std::size_t src = static_cast<std::size_t>(y) * width;
            std::copy_n(alpha.data() + src, width, page.pixels.data() + dst);
        }
        record_dirty(page, at.x, at.y, w, h);
        return {.page = p,
                .x = at.x,
                .y = at.y,
                .width = w,
                .height = h,
                .left = static_cast<float>(left - 1),
                .top = static_cast<float>(-top - 1),
                .scale = 1.0F};
    }

    GlyphImage put_color_rgba(const FT_Bitmap& bitmap, int left, int top) {
        const std::uint32_t width = bitmap.width;
        const std::uint32_t rows = bitmap.rows;
        const std::uint32_t w = width + 2U;
        const std::uint32_t h = rows + 2U;
        const auto [p, at] = allocate(w, h, false, true);
        AtlasPage& page = pages[p];
        const int pitch = bitmap.pitch;
        for (std::uint32_t y = 0; y < rows; ++y) {
            const unsigned char* src_row =
                pitch >= 0 ? bitmap.buffer +
                                 (static_cast<std::size_t>(y) * static_cast<std::size_t>(pitch))
                           : bitmap.buffer + (static_cast<std::size_t>(rows - 1U - y) *
                                              static_cast<std::size_t>(-pitch));
            for (std::uint32_t x = 0; x < width; ++x) {
                const std::size_t dst =
                    (((static_cast<std::size_t>(at.y + 1U + y) * page.width) + at.x + 1U + x) * 4U);
                const std::size_t s = static_cast<std::size_t>(x) * 4U;
                page.pixels[dst + 0U] = src_row[s + 2U];
                page.pixels[dst + 1U] = src_row[s + 1U];
                page.pixels[dst + 2U] = src_row[s + 0U];
                page.pixels[dst + 3U] = src_row[s + 3U];
            }
        }
        record_dirty(page, at.x, at.y, w, h);
        return {.page = p,
                .x = at.x,
                .y = at.y,
                .width = w,
                .height = h,
                .left = static_cast<float>(left - 1),
                .top = static_cast<float>(-top - 1),
                .scale = 1.0F,
                .color = true};
    }

    std::optional<GlyphImage> rasterize(Face& face, std::uint32_t index, int size, int outline) {
        FT_Int32 flags = FT_LOAD_DEFAULT;
        if (outline == 0 && FT_HAS_COLOR(face.ft)) {
            flags |= FT_LOAD_COLOR;
        }
        if (face.settings.antialiasing == Antialiasing::None) {
            flags |=
                face.settings.hinting == Hinting::None ? FT_LOAD_NO_HINTING : FT_LOAD_TARGET_MONO;
        } else if (face.settings.hinting == Hinting::None) {
            flags |= FT_LOAD_NO_HINTING;
        } else if (face.settings.hinting == Hinting::Light) {
            flags |= FT_LOAD_TARGET_LIGHT;
        } else {
            flags |= FT_LOAD_TARGET_NORMAL;
        }
        if (outline > 0) {
            flags |= FT_LOAD_NO_BITMAP;
        }
        const FT_Render_Mode mode = face.settings.antialiasing == Antialiasing::None
                                        ? FT_RENDER_MODE_MONO
                                        : FT_RENDER_MODE_NORMAL;
        set_size(face, size);
        if (FT_Load_Glyph(face.ft, index, flags) != 0) {
            return std::nullopt;
        }
        if (outline == 0) {
            if (face.ft->glyph->format != FT_GLYPH_FORMAT_BITMAP &&
                FT_Render_Glyph(face.ft->glyph, mode) != 0) {
                return std::nullopt;
            }
            const FT_Bitmap& bitmap = face.ft->glyph->bitmap;
            if (bitmap.width == 0 || bitmap.rows == 0) {
                return std::nullopt;
            }
            if (bitmap.pixel_mode == FT_PIXEL_MODE_BGRA) {
                return put_color_rgba(bitmap, face.ft->glyph->bitmap_left,
                                      face.ft->glyph->bitmap_top);
            }
            return put_coverage(coverage(bitmap), bitmap.width, bitmap.rows,
                                face.ft->glyph->bitmap_left, face.ft->glyph->bitmap_top);
        }
        FT_Stroker_Set(stroker, static_cast<FT_Fixed>(outline) * 16, FT_STROKER_LINECAP_BUTT,
                       FT_STROKER_LINEJOIN_ROUND, 0);
        FT_Glyph glyph = nullptr;
        if (FT_Get_Glyph(face.ft->glyph, &glyph) != 0) {
            return std::nullopt;
        }
        std::optional<GlyphImage> out;
        if (FT_Glyph_Stroke(&glyph, stroker, 1) == 0 &&
            FT_Glyph_To_Bitmap(&glyph, mode, nullptr, 1) == 0) {
            const auto* image = reinterpret_cast<FT_BitmapGlyph>(glyph);
            if (image->bitmap.width > 0 && image->bitmap.rows > 0) {
                out = put_coverage(coverage(image->bitmap), image->bitmap.width, image->bitmap.rows,
                                   image->left, image->top);
            }
        }
        FT_Done_Glyph(glyph);
        return out;
    }

    std::optional<GlyphImage> rasterize_msdf(Face& face, std::uint32_t index) {
        set_size(face, face.settings.msdf_size);
        if (FT_Load_Glyph(face.ft, index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0 ||
            face.ft->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
            return std::nullopt;
        }
        FT_Outline& outline = face.ft->glyph->outline;
        msdfgen::Shape shape;
        ShapeBuilder builder{.shape = &shape, .contour = nullptr, .position = {}};
        FT_Outline_Funcs funcs{};
        funcs.move_to = &ShapeBuilder::move_to;
        funcs.line_to = &ShapeBuilder::line_to;
        funcs.conic_to = &ShapeBuilder::conic_to;
        funcs.cubic_to = &ShapeBuilder::cubic_to;
        if (FT_Outline_Decompose(&outline, &funcs, &builder) != 0) {
            return std::nullopt;
        }
        if (!shape.contours.empty() && shape.contours.back().edges.empty()) {
            shape.contours.pop_back();
        }
        if (FT_Outline_Get_Orientation(&outline) == FT_ORIENTATION_POSTSCRIPT) {
            for (msdfgen::Contour& contour : shape.contours) {
                contour.reverse();
            }
        }
        shape.normalize();
        if (shape.contours.empty() || !shape.validate()) {
            return std::nullopt;
        }
        const double range = face.settings.msdf_pixel_range;
        const msdfgen::Shape::Bounds bounds = shape.getBounds(range / 2.0);
        const auto w = static_cast<int>(std::ceil(bounds.r - bounds.l));
        const auto h = static_cast<int>(std::ceil(bounds.t - bounds.b));
        if (w <= 0 || h <= 0) {
            return std::nullopt;
        }
        msdfgen::edgeColoringSimple(shape, 3.0);
        msdfgen::Bitmap<float, 4> field(w, h);
        const msdfgen::Projection projection(msdfgen::Vector2(1.0, 1.0),
                                             msdfgen::Vector2(-bounds.l, -bounds.b));
        msdfgen::generateMTSDF(field, shape, projection, msdfgen::Range(range),
                               msdfgen::MSDFGeneratorConfig(true));

        const auto uw = static_cast<std::uint32_t>(w);
        const auto uh = static_cast<std::uint32_t>(h);
        const auto [p, at] = allocate(uw, uh, true);
        AtlasPage& page = pages[p];
        for (int y = 0; y < h; ++y) {
            const float* row = field(0, h - 1 - y);
            for (int x = 0; x < w; ++x) {
                const std::size_t texel =
                    ((static_cast<std::size_t>(at.y) + static_cast<std::size_t>(y)) * page.width +
                     at.x + static_cast<std::size_t>(x)) *
                    4U;
                for (std::size_t c = 0; c < 4; ++c) {
                    const float value = row[(static_cast<std::size_t>(x) * 4U) + c] * 256.0F;
                    page.pixels[texel + c] =
                        static_cast<std::uint8_t>(std::clamp(value, 0.0F, 255.0F));
                }
            }
        }
        record_dirty(page, at.x, at.y, uw, uh);
        return GlyphImage{.page = p,
                          .x = at.x,
                          .y = at.y,
                          .width = uw,
                          .height = uh,
                          .left = static_cast<float>(bounds.l),
                          .top = static_cast<float>(-bounds.t),
                          .scale = 1.0F};
    }
};

Fonts::Fonts(asset::Assets& assets) : impl_(std::make_unique<Impl>()) {
    impl_->assets = &assets;
}

Fonts::~Fonts() = default;

void Fonts::begin_frame() noexcept {
    ++impl_->frame_pin_depth;
}

void Fonts::end_frame() noexcept {
    if (impl_->frame_pin_depth == 0) {
        return;
    }
    --impl_->frame_pin_depth;
    if (impl_->frame_pin_depth == 0) {
        impl_->flush_deferred_page_ops();
        std::ranges::fill(impl_->page_pinned, std::uint8_t{0});
        impl_->trim_overflow_pages();
    }
}

Result<TextLayout> Fonts::layout(std::string_view text, const LayoutOptions& options) {
    if (options.font_size < 1 || options.font_size > kMaxFontSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "font sizes go from 1 to " + std::to_string(kMaxFontSize));
    }
    auto chain = impl_->chain_for(options.font);
    if (!chain) {
        return chain.error();
    }
    TextLayout layout;
    layout.font = options.font;
    layout.font_size = options.font_size;
    std::size_t start = 0;
    std::size_t i = 0;
    while (true) {
        const std::size_t length = i < text.size() ? line_break_at(text, i) : 0;
        if (i < text.size() && length == 0) {
            ++i;
            continue;
        }
        const std::string_view paragraph = text.substr(start, i - start);
        const Shaped* found = &impl_->shape(chain.value(), options.font_size, paragraph, options);
        Shaped aligned;
        if (!options.tab_stops.empty() && paragraph.find('\t') != std::string_view::npos) {
            aligned = *found;
            align_tabs(aligned, paragraph, options.tab_stops);
            found = &aligned;
        }
        const Shaped& shaped = *found;
        const std::size_t first_line = layout.lines.size();
        Impl::break_lines(layout, paragraph, start, shaped.glyphs, (shaped.base % 2U) == 1U,
                          options);
        for (std::size_t l = first_line; l < layout.lines.size(); ++l) {
            Impl::place(layout, layout.lines[l], paragraph, start, shaped);
        }
        if (i >= text.size()) {
            break;
        }
        i += length;
        start = i;
    }
    layout.metrics = impl_->metrics(*impl_->faces[chain.value().faces[0]], options.font_size);
    std::vector<std::uint32_t> used;
    for (const Glyph& glyph : layout.glyphs) {
        if (glyph.index == 0) {
            ++layout.missing;
        }
        const Face& face = *impl_->faces[glyph.face];
        if (face.system) {
            ++layout.system;
        }
        if (std::ranges::find(used, glyph.face) == used.end()) {
            used.push_back(glyph.face);
            const FontMetrics metrics =
                impl_->metrics(*impl_->faces[glyph.face], options.font_size);
            layout.metrics.ascent = std::max(layout.metrics.ascent, metrics.ascent);
            layout.metrics.descent = std::max(layout.metrics.descent, metrics.descent);
        }
    }
    for (const Line& line : layout.lines) {
        layout.width = std::max(layout.width, line.width);
    }
    return layout;
}

void Fonts::set_system_fallback(bool on) {
    if (impl_->system_fallback != on) {
        impl_->system_fallback = on;
        impl_->shaped.clear();
        ++impl_->shaping_generation;
    }
}

bool Fonts::system_fallback() const {
    return impl_->system_fallback;
}

Result<FontMetrics> Fonts::metrics(std::string_view font, int size) {
    if (size < 1 || size > kMaxFontSize) {
        return make_error(ErrorCode::InvalidArgument,
                          "font sizes go from 1 to " + std::to_string(kMaxFontSize));
    }
    auto face = impl_->face_for(font);
    if (!face) {
        return face.error();
    }
    return impl_->metrics(*impl_->faces[face.value()], size);
}

bool Fonts::trim(TextLayout& layout, std::size_t line_index, float width, Overrun overrun,
                 std::string_view ellipsis, bool force_ellipsis) {
    if (overrun == Overrun::NoTrimming || line_index >= layout.lines.size()) {
        return false;
    }
    Line& line = layout.lines[line_index];
    const bool add_dots = overrun == Overrun::TrimEllipsis || overrun == Overrun::TrimWordEllipsis;
    if (line.width <= width && !(force_ellipsis && add_dots)) {
        return false;
    }
    const auto at = [&](std::uint32_t g) -> Glyph& {
        return layout.glyphs[line.first + (line.rtl ? line.count - 1 - g : g)];
    };
    std::vector<Glyph> dots;
    float dots_width = 0.0F;
    if (add_dots && line.count > 0) {
        std::vector<std::uint32_t> faces{at(0).face};
        if (const auto chain = impl_->chain_for(layout.font); chain) {
            for (const std::uint32_t face : chain.value().faces) {
                if (std::ranges::find(faces, face) == faces.end()) {
                    faces.push_back(face);
                }
            }
        }
        const auto has_all = [](const std::vector<Glyph>& glyphs) {
            return std::ranges::none_of(glyphs, [](const Glyph& g) { return g.index == 0; });
        };
        for (const std::string_view mark : {ellipsis, std::string_view("...")}) {
            for (const std::uint32_t face : faces) {
                dots = impl_->shape_plain(face, layout.font_size, mark);
                if (has_all(dots)) {
                    break;
                }
            }
            if (has_all(dots)) {
                break;
            }
        }
        if (!has_all(dots)) {
            dots = impl_->shape_plain(faces.front(), layout.font_size, ellipsis);
        }
        for (const Glyph& dot : dots) {
            dots_width += dot.advance;
        }
    }
    const bool by_word = overrun == Overrun::TrimWord || overrun == Overrun::TrimWordEllipsis;
    const float room = width - dots_width;
    std::uint32_t fit = 0;
    std::uint32_t word_fit = 0;
    float pen = 0.0F;
    for (std::uint32_t g = 0; g < line.count; ++g) {
        const Glyph& glyph = at(g);
        if (!glyph.space && pen + glyph.advance > room) {
            break;
        }
        pen += glyph.advance;
        fit = g + 1;
        if (glyph.space) {
            word_fit = g;
        }
    }
    std::uint32_t keep = by_word && word_fit > 0 ? word_fit : fit;
    while (keep > 0 && at(keep - 1).space) {
        --keep;
    }
    std::uint32_t end_byte = line.end;
    for (std::uint32_t g = keep; g < line.count; ++g) {
        end_byte = std::min(end_byte, at(g).cluster);
    }
    float kept_width = 0.0F;
    for (std::uint32_t g = 0; g < keep; ++g) {
        kept_width += at(g).advance;
    }
    const auto begin = layout.glyphs.begin() + line.first;
    if (line.rtl) {
        const std::uint32_t cut = line.count - keep;
        float left = line.count > 0 ? begin->x : 0.0F;
        for (std::uint32_t g = 0; g < cut; ++g) {
            left += begin[g].advance;
        }
        layout.glyphs.erase(begin, begin + cut);
        for (std::uint32_t g = 0; g < keep; ++g) {
            layout.glyphs[line.first + g].x += dots_width - left;
        }
        float x = 0.0F;
        std::uint32_t inserted = 0;
        for (Glyph dot : dots) {
            dot.x += x;
            dot.cluster = end_byte;
            x += dot.advance;
            layout.glyphs.insert(layout.glyphs.begin() + line.first + inserted, dot);
            ++inserted;
        }
        keep += inserted;
    } else {
        layout.glyphs.erase(begin + keep, begin + line.count);
        float x = kept_width;
        for (Glyph dot : dots) {
            dot.x += x;
            dot.cluster = end_byte;
            x += dot.advance;
            layout.glyphs.insert(layout.glyphs.begin() + line.first + keep, dot);
            ++keep;
        }
    }
    const std::uint32_t removed = line.count - keep;
    line.count = keep;
    line.end = end_byte;
    line.width = kept_width + dots_width;
    for (std::size_t l = line_index + 1; l < layout.lines.size(); ++l) {
        layout.lines[l].first -= removed;
    }
    layout.width = 0.0F;
    for (const Line& each : layout.lines) {
        layout.width = std::max(layout.width, each.width);
    }
    return true;
}

std::optional<GlyphImage> Fonts::glyph(std::uint32_t face_id, std::uint32_t index, int size,
                                       int outline_size) {
    if (face_id >= impl_->faces.size() || size < 1 || size > kMaxFontSize) {
        return std::nullopt;
    }
    Face& face = *impl_->faces[face_id];
    const bool msdf = face.msdf();
    const auto key =
        std::make_tuple(face_id, index, msdf ? 0 : size, msdf ? 0 : std::max(outline_size, 0));
    auto found = impl_->glyphs.find(key);
    if (found == impl_->glyphs.end()) {
        std::optional<GlyphImage> image =
            msdf ? impl_->rasterize_msdf(face, index)
                 : impl_->rasterize(face, index, size, std::max(outline_size, 0));
        if (image) {
            ++impl_->glyph_images;
            ++impl_->page_glyph_counts[image->page];
            impl_->page_live_area[image->page] += std::uint64_t{image->width} * image->height;
            impl_->pages[image->page].last_used = ++impl_->use_tick;
            impl_->pin_page(image->page);
        } else {
            if (impl_->failed_glyphs >= kMaxFailedGlyphs) {
                for (auto it = impl_->glyphs.begin(); it != impl_->glyphs.end();) {
                    if (!it->second.has_value()) {
                        it = impl_->glyphs.erase(it);
                    } else {
                        ++it;
                    }
                }
                impl_->failed_glyphs = 0;
            }
            ++impl_->failed_glyphs;
        }
        found = impl_->glyphs.emplace(key, image).first;
    } else if (const std::optional<GlyphImage>& cached = found->second; cached.has_value()) {
        impl_->pages[cached->page].last_used = ++impl_->use_tick;
        impl_->pin_page(cached->page);
    }
    std::optional<GlyphImage> image = found->second;
    if (image && msdf) {
        image->scale = static_cast<float>(size) / static_cast<float>(face.settings.msdf_size);
    }
    return image;
}

std::size_t Fonts::prewarm_msdf(std::string_view font, std::u32string_view codepoints,
                                jobs::Pool* pool) {
    auto chain = impl_->chain_for(font);
    if (!chain || chain.value().faces.empty()) {
        return 0U;
    }
    const std::uint32_t face_id = chain.value().faces[0];
    Face& face = *impl_->faces[face_id];
    if (!face.msdf()) {
        return 0U;
    }

    struct MsdfJob {
        std::uint32_t index = 0;
        msdfgen::Shape shape;
        msdfgen::Shape::Bounds bounds{};
        int w = 0;
        int h = 0;
        double range = 16.0;
        std::vector<std::uint8_t> rgba;
    };

    std::vector<MsdfJob> jobs;
    std::vector<std::uint32_t> seen;
    impl_->set_size(face, face.settings.msdf_size);

    for (const char32_t cp : codepoints) {
        const std::uint32_t glyph_index = FT_Get_Char_Index(face.ft, static_cast<FT_ULong>(cp));
        if (glyph_index == 0U || std::ranges::find(seen, glyph_index) != seen.end()) {
            continue;
        }
        seen.push_back(glyph_index);
        const auto key = std::make_tuple(face_id, glyph_index, 0, 0);
        if (impl_->glyphs.contains(key)) {
            continue;
        }
        if (FT_Load_Glyph(face.ft, glyph_index, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) != 0 ||
            face.ft->glyph->format != FT_GLYPH_FORMAT_OUTLINE) {
            continue;
        }
        FT_Outline& outline = face.ft->glyph->outline;
        msdfgen::Shape shape;
        ShapeBuilder builder{.shape = &shape, .contour = nullptr, .position = {}};
        FT_Outline_Funcs funcs{};
        funcs.move_to = &ShapeBuilder::move_to;
        funcs.line_to = &ShapeBuilder::line_to;
        funcs.conic_to = &ShapeBuilder::conic_to;
        funcs.cubic_to = &ShapeBuilder::cubic_to;
        if (FT_Outline_Decompose(&outline, &funcs, &builder) != 0) {
            continue;
        }
        if (!shape.contours.empty() && shape.contours.back().edges.empty()) {
            shape.contours.pop_back();
        }
        if (FT_Outline_Get_Orientation(&outline) == FT_ORIENTATION_POSTSCRIPT) {
            for (msdfgen::Contour& contour : shape.contours) {
                contour.reverse();
            }
        }
        shape.normalize();
        if (shape.contours.empty() || !shape.validate()) {
            continue;
        }
        const double range = face.settings.msdf_pixel_range;
        const msdfgen::Shape::Bounds bounds = shape.getBounds(range / 2.0);
        const auto w = static_cast<int>(std::ceil(bounds.r - bounds.l));
        const auto h = static_cast<int>(std::ceil(bounds.t - bounds.b));
        if (w <= 0 || h <= 0) {
            continue;
        }
        jobs.push_back({.index = glyph_index,
                        .shape = std::move(shape),
                        .bounds = bounds,
                        .w = w,
                        .h = h,
                        .range = range,
                        .rgba = {}});
    }

    auto run_one = [&](std::size_t idx) {
        MsdfJob& job = jobs[idx];
        msdfgen::edgeColoringSimple(job.shape, 3.0);
        msdfgen::Bitmap<float, 4> field(job.w, job.h);
        const msdfgen::Projection projection(msdfgen::Vector2(1.0, 1.0),
                                             msdfgen::Vector2(-job.bounds.l, -job.bounds.b));
        msdfgen::generateMTSDF(field, job.shape, projection, msdfgen::Range(job.range),
                               msdfgen::MSDFGeneratorConfig(true));
        job.rgba.resize(static_cast<std::size_t>(job.w) * static_cast<std::size_t>(job.h) * 4U);
        for (int y = 0; y < job.h; ++y) {
            const float* row = field(0, job.h - 1 - y);
            for (int x = 0; x < job.w; ++x) {
                const std::size_t dst =
                    ((static_cast<std::size_t>(y) * static_cast<std::size_t>(job.w)) +
                     static_cast<std::size_t>(x)) *
                    4U;
                for (std::size_t c = 0; c < 4U; ++c) {
                    const float value = row[(static_cast<std::size_t>(x) * 4U) + c] * 256.0F;
                    job.rgba[dst + c] = static_cast<std::uint8_t>(std::clamp(value, 0.0F, 255.0F));
                }
            }
        }
    };

    if (pool != nullptr && pool->thread_count() > 0 && jobs.size() > 1U) {
        pool->parallel_for(jobs.size(), run_one);
    } else {
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            run_one(i);
        }
    }

    std::size_t inserted = 0U;
    for (const MsdfJob& job : jobs) {
        const auto uw = static_cast<std::uint32_t>(job.w);
        const auto uh = static_cast<std::uint32_t>(job.h);
        const auto [p, at] = impl_->allocate(uw, uh, true);
        AtlasPage& page = impl_->pages[p];
        for (int y = 0; y < job.h; ++y) {
            const std::size_t dst =
                (((static_cast<std::size_t>(at.y) + static_cast<std::size_t>(y)) * page.width) +
                 at.x) *
                4U;
            const std::size_t src =
                static_cast<std::size_t>(y) * static_cast<std::size_t>(job.w) * 4U;
            std::copy_n(job.rgba.data() + src, static_cast<std::size_t>(job.w) * 4U,
                        page.pixels.data() + dst);
        }
        record_dirty(page, at.x, at.y, uw, uh);
        const GlyphImage image{.page = p,
                               .x = at.x,
                               .y = at.y,
                               .width = uw,
                               .height = uh,
                               .left = static_cast<float>(job.bounds.l),
                               .top = static_cast<float>(-job.bounds.t),
                               .scale = 1.0F};
        const auto key = std::make_tuple(face_id, job.index, 0, 0);
        impl_->glyphs.emplace(key, image);
        ++impl_->glyph_images;
        ++impl_->page_glyph_counts[p];
        impl_->page_live_area[p] += std::uint64_t{uw} * uh;
        impl_->pages[p].last_used = ++impl_->use_tick;
        impl_->pin_page(p);
        ++inserted;
    }
    return inserted;
}

Result<BakedMsdfAtlas> Fonts::export_msdf_atlas(std::string_view font,
                                                std::u32string_view codepoints, jobs::Pool* pool) {
    auto chain = impl_->chain_for(font);
    if (!chain || chain.value().faces.empty()) {
        return make_error(ErrorCode::NotFound, "font not found for MSDF export");
    }
    const std::uint32_t face_id = chain.value().faces[0];
    const Face& face = *impl_->faces[face_id];
    if (!face.msdf()) {
        return make_error(ErrorCode::InvalidArgument, "font does not have MSDF enabled");
    }
    (void)prewarm_msdf(font, codepoints, pool);

    BakedMsdfAtlas atlas;
    atlas.font_key = std::string(font);
    atlas.msdf_size = face.settings.msdf_size;
    atlas.msdf_pixel_range = face.settings.msdf_pixel_range;

    std::map<std::uint32_t, std::uint32_t> page_remap;
    std::vector<char32_t> seen_cp;
    for (const char32_t cp : codepoints) {
        if (std::ranges::find(seen_cp, cp) != seen_cp.end()) {
            continue;
        }
        seen_cp.push_back(cp);
        const std::uint32_t glyph_index = FT_Get_Char_Index(face.ft, static_cast<FT_ULong>(cp));
        if (glyph_index == 0U) {
            continue;
        }
        const auto it = impl_->glyphs.find(std::make_tuple(face_id, glyph_index, 0, 0));
        if (it == impl_->glyphs.end() || !it->second.has_value()) {
            continue;
        }
        const GlyphImage& img = *it->second;
        auto [pit, inserted] =
            page_remap.emplace(img.page, static_cast<std::uint32_t>(atlas.pages.size()));
        if (inserted) {
            const AtlasPage& src = impl_->pages[img.page];
            atlas.pages.push_back({.width = src.width, .height = src.height, .rgba = src.pixels});
        }
        atlas.glyphs.push_back({.codepoint = static_cast<std::uint32_t>(cp),
                                .glyph_index = glyph_index,
                                .page = pit->second,
                                .x = img.x,
                                .y = img.y,
                                .width = img.width,
                                .height = img.height,
                                .left = img.left,
                                .top = img.top});
    }
    return atlas;
}

Result<std::size_t> Fonts::import_msdf_atlas(const BakedMsdfAtlas& atlas) {
    auto chain = impl_->chain_for(atlas.font_key);
    if (!chain || chain.value().faces.empty()) {
        return make_error(ErrorCode::NotFound, "font not found for MSDF import");
    }
    const std::uint32_t face_id = chain.value().faces[0];
    const Face& face = *impl_->faces[face_id];
    if (!face.msdf()) {
        return make_error(ErrorCode::InvalidArgument, "font does not have MSDF enabled");
    }
    if (atlas.msdf_size != face.settings.msdf_size ||
        atlas.msdf_pixel_range != face.settings.msdf_pixel_range) {
        return make_error(ErrorCode::InvalidArgument, "MSDF atlas parameters do not match font");
    }

    const auto base_page = static_cast<std::uint32_t>(impl_->pages.size());
    for (const BakedMsdfPage& src : atlas.pages) {
        const std::uint64_t expected =
            static_cast<std::uint64_t>(src.width) * static_cast<std::uint64_t>(src.height) * 4U;
        if (src.rgba.size() != expected) {
            return make_error(ErrorCode::InvalidArgument, "MSDF atlas page buffer size mismatch");
        }
        AtlasPage page;
        page.width = src.width;
        page.height = src.height;
        page.pixels = src.rgba;
        page.version = 1;
        page.epoch = 1;
        page.incarnation = next_incarnation();
        page.last_used = ++impl_->use_tick;
        page.msdf = true;
        record_dirty(page, 0U, 0U, src.width, src.height);
        impl_->pages.push_back(std::move(page));
        impl_->shelves.emplace_back();
        impl_->page_bottoms.push_back(src.height);
        impl_->page_glyph_counts.push_back(0U);
        impl_->page_live_area.push_back(0U);
        impl_->page_allocated_area.push_back(static_cast<std::uint64_t>(src.width) * src.height);
        impl_->page_pinned.push_back(impl_->frame_pin_depth > 0 ? 1 : 0);
        impl_->page_needs_reset.push_back(0);
        impl_->page_needs_compact.push_back(0);
    }

    std::size_t imported = 0U;
    for (const BakedMsdfGlyph& g : atlas.glyphs) {
        if (g.page >= atlas.pages.size()) {
            continue;
        }
        const std::uint32_t target_page = base_page + g.page;
        const AtlasPage& page = impl_->pages[target_page];
        if (g.x > page.width || g.y > page.height || g.width > page.width - g.x ||
            g.height > page.height - g.y) {
            continue;
        }
        const GlyphImage image{.page = target_page,
                               .x = g.x,
                               .y = g.y,
                               .width = g.width,
                               .height = g.height,
                               .left = g.left,
                               .top = g.top,
                               .scale = 1.0F};
        const auto key = std::make_tuple(face_id, g.glyph_index, 0, 0);
        if (impl_->glyphs.try_emplace(key, image).second) {
            ++impl_->glyph_images;
            ++impl_->page_glyph_counts[target_page];
            impl_->page_live_area[target_page] += std::uint64_t{g.width} * g.height;
            ++imported;
        }
    }
    return imported;
}

FaceInfo Fonts::face_info(std::uint32_t face_id) const {
    if (face_id >= impl_->faces.size() || !impl_->faces[face_id]) {
        return {};
    }
    const Face& face = *impl_->faces[face_id];
    return {.msdf = face.msdf(),
            .color = FT_HAS_COLOR(face.ft) != 0,
            .msdf_pixel_range = face.msdf() ? face.settings.msdf_pixel_range : 0,
            .antialiasing = face.settings.antialiasing,
            .path = face.path,
            .system = face.system};
}

std::vector<DirtyRect> AtlasPage::dirty_regions_since(std::uint64_t uploaded_version) const {
    if (uploaded_version == version) {
        return {};
    }
    if (uploaded_version > version || uploaded_version < dirty_base || dirty.empty() ||
        width == 0 || height == 0) {
        return {{.x = 0, .y = 0, .width = width, .height = height, .version = version}};
    }
    std::vector<DirtyRect> out;
    for (const DirtyRect& rect : dirty) {
        if (rect.version > uploaded_version) {
            out.push_back(rect);
        }
    }
    if (out.empty()) {
        return {};
    }
    bool merged_any = true;
    while (merged_any && out.size() > 1) {
        merged_any = false;
        for (std::size_t i = 0; i < out.size() && !merged_any; ++i) {
            for (std::size_t j = i + 1; j < out.size(); ++j) {
                const DirtyRect combined = union_rect(out[i], out[j]);
                if (rect_area(combined) <=
                    rect_area(out[i]) + rect_area(out[j]) + kCoalescePaddingArea) {
                    out[i] = combined;
                    out.erase(out.begin() + static_cast<std::ptrdiff_t>(j));
                    merged_any = true;
                    break;
                }
            }
        }
    }
    while (out.size() > kMaxCoalescedRects) {
        std::size_t best_i = 0;
        std::size_t best_j = 1;
        std::uint64_t best_waste = std::numeric_limits<std::uint64_t>::max();
        for (std::size_t i = 0; i < out.size(); ++i) {
            for (std::size_t j = i + 1; j < out.size(); ++j) {
                const DirtyRect combined = union_rect(out[i], out[j]);
                const std::uint64_t waste =
                    rect_area(combined) - rect_area(out[i]) - rect_area(out[j]);
                if (waste < best_waste) {
                    best_waste = waste;
                    best_i = i;
                    best_j = j;
                }
            }
        }
        out[best_i] = union_rect(out[best_i], out[best_j]);
        out.erase(out.begin() + static_cast<std::ptrdiff_t>(best_j));
    }
    std::uint64_t covered = 0;
    for (const DirtyRect& rect : out) {
        covered += rect_area(rect);
    }
    if (covered * 2 >= std::uint64_t{width} * height) {
        return {{.x = 0, .y = 0, .width = width, .height = height, .version = version}};
    }
    return out;
}

void Fonts::set_max_pages(std::size_t max_pages) {
    impl_->max_pages = std::max<std::size_t>(1, max_pages);
    if (impl_->frame_pin_depth == 0 && impl_->pages.size() > impl_->max_pages) {
        impl_->clear_pages();
    }
}

std::size_t Fonts::max_pages() const {
    return impl_->max_pages;
}

std::uint64_t Fonts::id() const noexcept {
    return impl_->id;
}

std::uint64_t Fonts::generation() const {
    return impl_->generation;
}

std::uint64_t Fonts::shaping_generation() const {
    return impl_->shaping_generation;
}

std::size_t Fonts::face_count() const {
    return impl_->faces.size();
}

const std::vector<AtlasPage>& Fonts::pages() const {
    return impl_->pages;
}

asset::Assets& Fonts::assets() const {
    return *impl_->assets;
}

std::size_t Fonts::glyph_count() const {
    return impl_->glyph_images;
}

std::size_t Fonts::failed_glyph_count() const {
    return impl_->failed_glyphs;
}

Result<void> check_font_data(std::string_view bytes) {
    FT_Library library = nullptr;
    if (FT_Init_FreeType(&library) != 0) {
        return make_error(ErrorCode::PlatformFailure, "FreeType didn't start");
    }
    const std::string copy(bytes);
    FT_Face face = nullptr;
    const bool opened = open_face(library, copy, face);
    if (opened) {
        FT_Done_Face(face);
    }
    FT_Done_FreeType(library);
    if (!opened) {
        return make_error(ErrorCode::InvalidArgument, "not a TrueType or OpenType font");
    }
    return {};
}

}
