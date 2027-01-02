// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/text/line_break.hpp"
#include "slash/text/msdf_atlas.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace slash::text {

inline constexpr std::string_view kFontSuffix = ".font.json";
inline constexpr int kDefaultFontSize = 16;
inline constexpr int kMaxFontSize = 1024;

enum class Antialiasing : std::uint8_t {
    None,
    Grayscale,
};

enum class Hinting : std::uint8_t {
    None,
    Light,
    Normal,
};

struct FontSettings {
    std::string font;
    Antialiasing antialiasing = Antialiasing::Grayscale;
    Hinting hinting = Hinting::Light;
    bool multichannel_signed_distance_field = false;
    int msdf_pixel_range = 16;
    int msdf_size = 48;
    std::vector<std::string> fallbacks;
    bool allow_system_fallback = true;
    std::map<std::string, bool, std::less<>> language_support;
    std::map<std::string, bool, std::less<>> script_support;

    bool operator==(const FontSettings&) const = default;
};

struct FontData {
    std::string bytes;
};

void add_asset_types(asset::Assets& assets);

[[nodiscard]] json::Value font_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_font(const json::Value& doc);
[[nodiscard]] Result<FontSettings> parse_font(const json::Value& doc);

[[nodiscard]] bool is_font_path(std::string_view path);

[[nodiscard]] Result<void> check_font_data(std::string_view bytes);

[[nodiscard]] std::span<const std::uint8_t> default_font();

struct FontMetrics {
    float ascent = 0.0F;
    float descent = 0.0F;
    [[nodiscard]] float height() const { return ascent + descent; }
};

enum class Autowrap : std::uint8_t {
    Off,
    Arbitrary,
    Word,
    WordSmart,
};

enum class Overrun : std::uint8_t {
    NoTrimming,
    TrimChar,
    TrimWord,
    TrimEllipsis,
    TrimWordEllipsis,
};

enum class Direction : std::uint8_t {
    Auto,
    Ltr,
    Rtl,
};

[[nodiscard]] std::optional<Autowrap> parse_autowrap(std::string_view name);
[[nodiscard]] std::optional<Overrun> parse_overrun(std::string_view name);
[[nodiscard]] std::optional<Direction> parse_direction(std::string_view name);

[[nodiscard]] std::vector<std::uint8_t> box_font(std::u32string_view characters,
                                                 std::string_view family = "Boxes");

[[nodiscard]] bool is_language_code(std::string_view code);
[[nodiscard]] bool is_script_code(std::string_view code);

struct LayoutOptions {
    std::string font{}; // NOLINT(readability-redundant-member-init): "" is the default font
    int font_size = kDefaultFontSize;
    Autowrap autowrap = Autowrap::Off;
    float width = 0.0F;
    Direction direction = Direction::Auto;
    std::string language{};              // NOLINT(readability-redundant-member-init)
    std::vector<float> tab_stops{};      // NOLINT(readability-redundant-member-init)
    std::vector<std::string> features{}; // NOLINT(readability-redundant-member-init)
};

struct Glyph {
    std::uint32_t face = 0;
    std::uint32_t index = 0;
    std::uint32_t cluster = 0;
    float x = 0.0F;
    float y = 0.0F;
    float advance = 0.0F;
    bool space = false;
    bool rtl = false;
};

struct Line {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    float width = 0.0F;
    bool paragraph_end = false;
    bool rtl = false;
};

[[nodiscard]] bool stretches(const Line& line, const Glyph& glyph);

struct TextLayout {
    std::vector<Glyph> glyphs;
    std::vector<Line> lines;
    FontMetrics metrics;
    std::string font;
    int font_size = kDefaultFontSize;
    float width = 0.0F;
    std::uint32_t missing = 0;
    std::uint32_t system = 0;
};

struct GlyphImage {
    std::uint32_t page = 0;
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    float left = 0.0F;
    float top = 0.0F;
    float scale = 1.0F;
    bool color = false;
};

struct DirtyRect {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t version = 0;
};

struct AtlasPage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    std::uint64_t version = 0;
    std::uint64_t epoch = 1;
    std::uint64_t incarnation = 0;
    std::uint64_t last_used = 0;
    bool msdf = false;
    bool color = false;
    std::vector<DirtyRect> dirty;
    std::uint64_t dirty_base = 0;

    [[nodiscard]] std::uint32_t bytes_per_texel() const noexcept {
        return (msdf || color) ? 4U : 1U;
    }
    [[nodiscard]] std::size_t byte_size() const noexcept { return pixels.size(); }
    [[nodiscard]] std::vector<DirtyRect> dirty_regions_since(std::uint64_t uploaded_version) const;
};

struct FaceInfo {
    bool msdf = false;
    bool color = false;
    int msdf_pixel_range = 0;
    Antialiasing antialiasing = Antialiasing::Grayscale;
    std::string path;
    bool system = false;
};

class Fonts {
public:
    static constexpr std::size_t kDefaultMaxAtlasPages = 16;

    class FramePin {
    public:
        explicit FramePin(Fonts& fonts) noexcept : fonts_(&fonts) { fonts_->begin_frame(); }
        ~FramePin() noexcept {
            if (fonts_ != nullptr) {
                fonts_->end_frame();
            }
        }
        FramePin(const FramePin&) = delete;
        FramePin& operator=(const FramePin&) = delete;
        FramePin(FramePin&& other) noexcept : fonts_(other.fonts_) { other.fonts_ = nullptr; }
        FramePin& operator=(FramePin&& other) noexcept {
            if (this != &other) {
                if (fonts_ != nullptr) {
                    fonts_->end_frame();
                }
                fonts_ = other.fonts_;
                other.fonts_ = nullptr;
            }
            return *this;
        }

    private:
        Fonts* fonts_ = nullptr;
    };

    explicit Fonts(asset::Assets& assets);
    ~Fonts();
    Fonts(const Fonts&) = delete;
    Fonts& operator=(const Fonts&) = delete;
    Fonts(Fonts&&) = delete;
    Fonts& operator=(Fonts&&) = delete;

    void begin_frame() noexcept;
    void end_frame() noexcept;
    [[nodiscard]] FramePin pin_frame() noexcept { return FramePin(*this); }

    [[nodiscard]] Result<TextLayout> layout(std::string_view text, const LayoutOptions& options);

    void set_system_fallback(bool on);
    [[nodiscard]] bool system_fallback() const;

    void set_max_pages(std::size_t max_pages);
    [[nodiscard]] std::size_t max_pages() const;
    [[nodiscard]] std::uint64_t id() const noexcept;
    [[nodiscard]] std::uint64_t generation() const;
    [[nodiscard]] std::uint64_t shaping_generation() const;
    [[nodiscard]] std::size_t face_count() const;

    [[nodiscard]] Result<FontMetrics> metrics(std::string_view font, int size);

    bool trim(TextLayout& layout, std::size_t line, float width, Overrun overrun,
              std::string_view ellipsis = "…", bool force_ellipsis = false);

    [[nodiscard]] std::optional<GlyphImage> glyph(std::uint32_t face, std::uint32_t index, int size,
                                                  int outline_size = 0);
    [[nodiscard]] std::size_t prewarm_msdf(std::string_view font, std::u32string_view codepoints,
                                           jobs::Pool* pool = nullptr);
    [[nodiscard]] Result<BakedMsdfAtlas> export_msdf_atlas(std::string_view font,
                                                           std::u32string_view codepoints,
                                                           jobs::Pool* pool = nullptr);
    [[nodiscard]] Result<std::size_t> import_msdf_atlas(const BakedMsdfAtlas& atlas);
    [[nodiscard]] FaceInfo face_info(std::uint32_t face) const;

    [[nodiscard]] const std::vector<AtlasPage>& pages() const;
    [[nodiscard]] asset::Assets& assets() const;
    [[nodiscard]] std::size_t glyph_count() const;
    [[nodiscard]] std::size_t failed_glyph_count() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::vector<std::uint32_t> character_breaks(std::u32string_view text);

class ShapedLine {
public:
    struct Cluster {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        std::uint32_t first = 0;
        std::uint32_t count = 0;
        float x = 0.0F;
        float advance = 0.0F;
        bool rtl = false;
        bool space = false;
        bool punctuation = false;
    };
    struct Caret {
        bool found = false;
        float x = 0.0F;
        float top = 0.0F;
        float height = 0.0F;
        Direction direction = Direction::Auto;
    };
    struct Carets {
        Caret leading;
        Caret trailing;
    };

    ShapedLine() = default;
    ShapedLine(std::string_view text, const TextLayout& layout, std::size_t line = 0);

    [[nodiscard]] const std::vector<Cluster>& clusters() const { return clusters_; }
    [[nodiscard]] std::uint32_t start() const { return start_; }
    [[nodiscard]] std::uint32_t end() const { return end_; }
    [[nodiscard]] float width() const { return width_; }
    [[nodiscard]] float origin() const { return origin_; }
    [[nodiscard]] float height() const { return height_; }

    [[nodiscard]] Carets carets(std::uint32_t position) const;
    [[nodiscard]] std::vector<std::pair<float, float>> selection(std::uint32_t start,
                                                                 std::uint32_t end) const;
    [[nodiscard]] std::uint32_t hit_test(float x) const;
    [[nodiscard]] std::vector<std::uint32_t> word_breaks() const;
    [[nodiscard]] std::uint32_t next_character(std::uint32_t position) const;
    [[nodiscard]] std::uint32_t previous_character(std::uint32_t position) const;
    [[nodiscard]] std::uint32_t closest_character(std::uint32_t position) const;
    [[nodiscard]] Direction dominant_direction(std::uint32_t start, std::uint32_t end) const;

private:
    std::vector<Cluster> clusters_;
    std::vector<std::uint32_t> breaks_;
    std::uint32_t start_ = 0;
    std::uint32_t end_ = 0;
    float width_ = 0.0F;
    float origin_ = 0.0F;
    float height_ = 0.0F;
};

[[nodiscard]] std::string to_upper(std::string_view text);
[[nodiscard]] char32_t to_upper(char32_t c);

[[nodiscard]] std::string_view first_characters(std::string_view text, std::size_t count);

[[nodiscard]] std::size_t character_index(std::string_view text, std::size_t byte);

}
