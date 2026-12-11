// Aseprite files, from the format's public specification (aseprite/docs/ase-file-specs.md): a
// 128-byte header, then each frame's header and its chunks, little-endian. Read here: layers
// (0x2004), cels (0x2005: raw, linked and zlib-compressed), tags (0x2018), palettes (0x2019 and
// the old 0x0004 and 0x0011) and slices (0x2022). Tilemap layers and their tilesets are left out.
#include "slash/canvas/aseprite.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::canvas {
namespace {

constexpr std::uint16_t kFileMagic = 0xA5E0;
constexpr std::uint16_t kFrameMagic = 0xF1FA;
constexpr int kMaxSide = 16384;
constexpr int kMaxFrames = 65535;
constexpr std::size_t kMaxAnimationFrames = std::size_t{1} << 20;

enum Chunk : std::uint16_t {
    kOldPalette = 0x0004,
    kOldPalette64 = 0x0011,
    kLayer = 0x2004,
    kCel = 0x2005,
    kTags = 0x2018,
    kPalette = 0x2019,
    kSlice = 0x2022,
};

// Reads little-endian values from bytes, remembering whether it ran past their end.
class Reader {
public:
    explicit Reader(std::string_view bytes) : bytes_(bytes) {}

    [[nodiscard]] bool failed() const { return failed_; }
    [[nodiscard]] std::size_t at() const { return at_; }
    [[nodiscard]] std::size_t left() const { return failed_ ? 0 : bytes_.size() - at_; }

    std::uint64_t unsigned_int(std::size_t size) {
        if (failed_ || size > bytes_.size() - at_) {
            failed_ = true;
            return 0;
        }
        std::uint64_t value = 0;
        for (std::size_t i = 0; i < size; ++i) {
            value |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes_[at_ + i]))
                     << (8 * i);
        }
        at_ += size;
        return value;
    }
    std::uint8_t byte() { return static_cast<std::uint8_t>(unsigned_int(1)); }
    std::uint16_t word() { return static_cast<std::uint16_t>(unsigned_int(2)); }
    std::int16_t short_int() { return static_cast<std::int16_t>(word()); }
    std::uint32_t dword() { return static_cast<std::uint32_t>(unsigned_int(4)); }
    std::int32_t long_int() { return static_cast<std::int32_t>(dword()); }
    void skip(std::size_t size) {
        if (failed_ || size > bytes_.size() - at_) {
            failed_ = true;
            return;
        }
        at_ += size;
    }
    std::string_view take(std::size_t size) {
        if (failed_ || size > bytes_.size() - at_) {
            failed_ = true;
            return {};
        }
        const std::string_view out = bytes_.substr(at_, size);
        at_ += size;
        return out;
    }
    std::string string() { return std::string(take(word())); }

private:
    std::string_view bytes_;
    std::size_t at_ = 0;
    bool failed_ = false;
};

std::size_t at(int value) {
    return static_cast<std::size_t>(value);
}

Error broken(std::string_view what) {
    return make_error(ErrorCode::InvalidArgument,
                      "not an Aseprite file it can read: " + std::string(what));
}

struct Palette {
    std::vector<std::array<std::uint8_t, 4>> colors;

    void set(std::size_t index, std::array<std::uint8_t, 4> color) {
        if (index >= colors.size()) {
            colors.resize(index + 1, {0, 0, 0, 255});
        }
        colors[index] = color;
    }
};

// A cel's pixels in the file's color depth, made RGBA.
Result<std::vector<std::uint8_t>> to_rgba(std::string_view pixels, int width, int height, int depth,
                                          const Palette& palette, int transparent,
                                          bool background) {
    const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    const std::size_t per_pixel = static_cast<std::size_t>(depth) / 8;
    if (pixels.size() < count * per_pixel) {
        return broken("a cel has fewer pixels than its size");
    }
    std::vector<std::uint8_t> out(count * 4);
    const auto* in = reinterpret_cast<const std::uint8_t*>(pixels.data());
    for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t* to = &out[i * 4];
        if (depth == 32) {
            std::memcpy(to, in + (i * 4), 4);
        } else if (depth == 16) {
            const std::uint8_t value = in[i * 2];
            to[0] = value;
            to[1] = value;
            to[2] = value;
            to[3] = in[(i * 2) + 1];
        } else {
            const std::uint8_t index = in[i];
            if (index == transparent && !background) {
                to[3] = 0;
                continue;
            }
            const std::array<std::uint8_t, 4> color =
                index < palette.colors.size() ? palette.colors[index]
                                              : std::array<std::uint8_t, 4>{0, 0, 0, 255};
            std::memcpy(to, color.data(), 4);
        }
    }
    return out;
}

// Draws src over dst (straight alpha), src scaled by opacity (0 to 255).
void blend(std::uint8_t* dst, const std::uint8_t* src, unsigned opacity) {
    const unsigned src_alpha = (src[3] * opacity + 127) / 255;
    if (src_alpha == 0) {
        return;
    }
    const unsigned dst_alpha = dst[3];
    const unsigned out_alpha = src_alpha + ((dst_alpha * (255 - src_alpha) + 127) / 255);
    for (int c = 0; c < 3; ++c) {
        const unsigned value = (src[c] * src_alpha * 255) +
                               (dst[c] * dst_alpha * (255 - src_alpha)) + ((out_alpha * 255) / 2);
        dst[c] = static_cast<std::uint8_t>(value / (out_alpha * 255));
    }
    dst[3] = static_cast<std::uint8_t>(out_alpha);
}

// Whether a layer draws: it and every group it is in are visible.
bool shown(const AsepriteFile& file, int layer) {
    for (int at = layer; at >= 0; at = file.layers[static_cast<std::size_t>(at)].parent) {
        if (!file.layers[static_cast<std::size_t>(at)].visible) {
            return false;
        }
    }
    return true;
}

// Whether layer is ancestor or inside it.
bool within(const AsepriteFile& file, int layer, int ancestor) {
    for (int at = layer; at >= 0; at = file.layers[static_cast<std::size_t>(at)].parent) {
        if (at == ancestor) {
            return true;
        }
    }
    return false;
}

// A tag's frames in the order it plays them once.
std::vector<int> tag_frames(const AsepriteTag& tag) {
    std::vector<int> forward;
    for (int i = tag.from; i <= tag.to; ++i) {
        forward.push_back(i);
    }
    std::vector<int> backward(forward.rbegin(), forward.rend());
    const auto bounce = [](std::vector<int> first, const std::vector<int>& then) {
        // There and back, without repeating either end.
        for (std::size_t i = 1; i + 1 < then.size(); ++i) {
            first.push_back(then[i]);
        }
        return first;
    };
    if (tag.direction == "reverse") {
        return backward;
    }
    if (tag.direction == "pingpong") {
        return bounce(forward, backward);
    }
    if (tag.direction == "pingpong_reverse") {
        return bounce(backward, forward);
    }
    return forward;
}

// The duration most frames have, in milliseconds: the animations' frame rate.
int common_duration(const AsepriteFile& file) {
    std::vector<int> durations;
    durations.reserve(file.frames.size());
    for (const AsepriteFrame& frame : file.frames) {
        durations.push_back(frame.duration_ms);
    }
    std::ranges::sort(durations);
    int best = durations.empty() ? 100 : durations.front();
    std::size_t best_count = 0;
    for (std::size_t i = 0; i < durations.size();) {
        std::size_t j = i;
        while (j < durations.size() && durations[j] == durations[i]) {
            ++j;
        }
        if (j - i > best_count) {
            best = durations[i];
            best_count = j - i;
        }
        i = j;
    }
    return std::max(best, 1);
}

} // namespace

Result<AsepriteFile> parse_aseprite(std::string_view bytes) {
    Reader in(bytes);
    in.dword(); // the file's size
    if (in.word() != kFileMagic) {
        return broken("its header has no Aseprite magic number");
    }
    AsepriteFile file;
    const int frame_count = in.word();
    file.width = in.word();
    file.height = in.word();
    file.color_depth = in.word();
    const std::uint32_t flags = in.dword();
    in.skip(2 + 4 + 4); // speed, then two reserved
    const int transparent = in.byte();
    in.skip(3);
    in.skip(2 + 1 + 1 + 2 + 2 + 2 + 2 + 84); // colors, pixel ratio, grid, reserved
    if (in.failed()) {
        return broken("its header is cut short");
    }
    if (file.width <= 0 || file.height <= 0 || file.width > kMaxSide || file.height > kMaxSide) {
        return broken("its canvas is " + std::to_string(file.width) + "x" +
                      std::to_string(file.height) + ", not 1 to 16384 pixels a side");
    }
    if (file.color_depth != 32 && file.color_depth != 16 && file.color_depth != 8) {
        return broken("its color depth is " + std::to_string(file.color_depth) + " bits");
    }
    if (frame_count <= 0 || frame_count > kMaxFrames) {
        return broken("it has no frames");
    }
    const bool layer_opacity = (flags & 1U) != 0;
    Palette palette;
    bool new_palette = false;
    std::vector<int> group_at_level; // the last group seen at each level
    // Linked cels, resolved once every frame is read: (frame, cel index, frame it links to).
    struct Link {
        std::size_t frame;
        std::size_t cel;
        int to;
    };
    std::vector<Link> links;
    // Indexed cels keep their raw pixels until the palette (which may come later) is known.
    struct Indexed {
        std::size_t frame;
        std::size_t cel;
        std::string pixels;
    };
    std::vector<Indexed> indexed;
    bool told_blend = false;
    bool told_tilemap = false;

    for (int f = 0; f < frame_count; ++f) {
        const std::size_t frame_start = in.at();
        const std::uint32_t frame_bytes = in.dword();
        if (in.word() != kFrameMagic || frame_bytes < 16) {
            return broken("frame " + std::to_string(f) + " has no frame magic number");
        }
        const std::uint16_t old_chunks = in.word();
        AsepriteFrame frame;
        frame.duration_ms = std::max<int>(in.word(), 1);
        in.skip(2);
        const std::uint32_t new_chunks = in.dword();
        const std::uint32_t chunks = new_chunks != 0 ? new_chunks : old_chunks;
        for (std::uint32_t c = 0; c < chunks && !in.failed(); ++c) {
            const std::uint32_t chunk_size = in.dword();
            const std::uint16_t type = in.word();
            if (chunk_size < 6 || chunk_size - 6 > in.left()) {
                return broken("a chunk in frame " + std::to_string(f) + " is cut short");
            }
            Reader chunk(in.take(chunk_size - 6));
            switch (type) {
            case kLayer: {
                AsepriteLayer layer;
                const std::uint16_t layer_flags = chunk.word();
                const std::uint16_t layer_type = chunk.word();
                layer.level = chunk.word();
                chunk.skip(4); // default size
                layer.blend_mode = chunk.word();
                layer.opacity = chunk.byte();
                chunk.skip(3);
                layer.name = chunk.string();
                layer.visible = (layer_flags & 1U) != 0;
                layer.background = (layer_flags & 8U) != 0;
                layer.group = layer_type == 1;
                if (!layer_opacity) {
                    layer.opacity = 255;
                }
                if (layer.level > 0 &&
                    static_cast<std::size_t>(layer.level) <= group_at_level.size()) {
                    layer.parent = group_at_level[static_cast<std::size_t>(layer.level) - 1];
                }
                const int index = static_cast<int>(file.layers.size());
                group_at_level.resize(static_cast<std::size_t>(layer.level) + 1, -1);
                group_at_level[static_cast<std::size_t>(layer.level)] = layer.group ? index : -1;
                if (layer_type == 2) {
                    layer.visible = false; // tilemaps aren't read
                    if (!told_tilemap) {
                        file.notes.emplace_back("tilemap layers are left out");
                        told_tilemap = true;
                    }
                }
                if (layer.blend_mode != 0 && !told_blend) {
                    file.notes.emplace_back("layers' blend modes other than normal draw as normal");
                    told_blend = true;
                }
                file.layers.push_back(std::move(layer));
                break;
            }
            case kCel: {
                AsepriteCel cel;
                cel.layer = chunk.word();
                cel.x = chunk.short_int();
                cel.y = chunk.short_int();
                cel.opacity = chunk.byte();
                const std::uint16_t cel_type = chunk.word();
                chunk.skip(2 + 5); // z-index, reserved
                if (cel_type == 1) {
                    links.push_back({.frame = static_cast<std::size_t>(f),
                                     .cel = frame.cels.size(),
                                     .to = chunk.word()});
                    frame.cels.push_back(std::move(cel));
                    break;
                }
                if (cel_type != 0 && cel_type != 2) {
                    break; // a tilemap's
                }
                cel.width = chunk.word();
                cel.height = chunk.word();
                if (cel.width > kMaxSide || cel.height > kMaxSide) {
                    return broken("a cel is larger than 16384 pixels a side");
                }
                const std::size_t size = static_cast<std::size_t>(cel.width) *
                                         static_cast<std::size_t>(cel.height) *
                                         static_cast<std::size_t>(file.color_depth / 8);
                std::string pixels;
                if (cel_type == 0) {
                    pixels = std::string(chunk.take(size));
                } else {
                    auto inflated = render::inflate_zlib(chunk.take(chunk.left()), size);
                    if (!inflated) {
                        return broken("a cel's pixels: " + inflated.error().message);
                    }
                    pixels = std::move(inflated).value();
                }
                if (chunk.failed() || pixels.size() < size) {
                    return broken("a cel in frame " + std::to_string(f) + " is cut short");
                }
                if (file.color_depth == 8) {
                    indexed.push_back({.frame = static_cast<std::size_t>(f),
                                       .cel = frame.cels.size(),
                                       .pixels = std::move(pixels)});
                } else {
                    auto rgba = to_rgba(pixels, cel.width, cel.height, file.color_depth, palette,
                                        transparent, false);
                    if (!rgba) {
                        return rgba.error();
                    }
                    cel.rgba = std::move(rgba).value();
                }
                frame.cels.push_back(std::move(cel));
                break;
            }
            case kTags: {
                const std::uint16_t count = chunk.word();
                chunk.skip(8);
                for (std::uint16_t t = 0; t < count && !chunk.failed(); ++t) {
                    AsepriteTag tag;
                    tag.from = chunk.word();
                    tag.to = chunk.word();
                    const std::uint8_t direction = chunk.byte();
                    tag.repeat = chunk.word();
                    chunk.skip(6 + 3 + 1);
                    tag.name = chunk.string();
                    constexpr std::array<std::string_view, 4> kDirections{
                        "forward", "reverse", "pingpong", "pingpong_reverse"};
                    tag.direction = std::string(
                        direction < kDirections.size() ? kDirections[direction] : kDirections[0]);
                    tag.from = std::clamp(tag.from, 0, frame_count - 1);
                    tag.to = std::clamp(tag.to, tag.from, frame_count - 1);
                    file.tags.push_back(std::move(tag));
                }
                break;
            }
            case kPalette: {
                new_palette = true;
                chunk.dword(); // the palette's new size
                const std::uint32_t first = chunk.dword();
                const std::uint32_t last = chunk.dword();
                chunk.skip(8);
                for (std::uint32_t i = first; i <= last && i < 65536 && !chunk.failed(); ++i) {
                    const std::uint16_t entry_flags = chunk.word();
                    const std::array<std::uint8_t, 4> color{chunk.byte(), chunk.byte(),
                                                            chunk.byte(), chunk.byte()};
                    if ((entry_flags & 1U) != 0) {
                        chunk.string();
                    }
                    palette.set(i, color);
                }
                break;
            }
            case kOldPalette:
            case kOldPalette64: {
                if (new_palette) {
                    break;
                }
                const std::uint16_t packets = chunk.word();
                std::size_t index = 0;
                for (std::uint16_t p = 0; p < packets && !chunk.failed(); ++p) {
                    index += chunk.byte();
                    std::size_t count = chunk.byte();
                    count = count == 0 ? 256 : count;
                    for (std::size_t i = 0; i < count && !chunk.failed(); ++i, ++index) {
                        std::array<std::uint8_t, 4> color{chunk.byte(), chunk.byte(), chunk.byte(),
                                                          255};
                        if (type == kOldPalette64) {
                            for (int k = 0; k < 3; ++k) {
                                color[static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(
                                    (color[static_cast<std::size_t>(k)] * 255) / 63);
                            }
                        }
                        palette.set(index, color);
                    }
                }
                break;
            }
            case kSlice: {
                AsepriteSlice slice;
                const std::uint32_t keys = chunk.dword();
                const std::uint32_t slice_flags = chunk.dword();
                chunk.dword();
                slice.name = chunk.string();
                for (std::uint32_t k = 0; k < keys && k < 65536 && !chunk.failed(); ++k) {
                    AsepriteSliceKey key;
                    key.frame = static_cast<int>(chunk.dword());
                    key.x = chunk.long_int();
                    key.y = chunk.long_int();
                    key.width = static_cast<int>(chunk.dword());
                    key.height = static_cast<int>(chunk.dword());
                    if ((slice_flags & 1U) != 0) {
                        key.has_center = true;
                        key.center_x = chunk.long_int();
                        key.center_y = chunk.long_int();
                        key.center_width = static_cast<int>(chunk.dword());
                        key.center_height = static_cast<int>(chunk.dword());
                    }
                    if ((slice_flags & 2U) != 0) {
                        key.has_pivot = true;
                        key.pivot_x = chunk.long_int();
                        key.pivot_y = chunk.long_int();
                    }
                    slice.keys.push_back(key);
                }
                if (!chunk.failed()) {
                    file.slices.push_back(std::move(slice));
                }
                break;
            }
            default:
                break; // color profiles, user data, tilesets and the rest
            }
            if (chunk.failed()) {
                return broken("a chunk (type " + std::to_string(type) + ") in frame " +
                              std::to_string(f) + " is cut short");
            }
        }
        if (in.failed() || in.at() - frame_start > frame_bytes) {
            return broken("frame " + std::to_string(f) + " is cut short");
        }
        file.frames.push_back(std::move(frame));
    }
    for (const Indexed& cel : indexed) {
        AsepriteCel& to = file.frames[cel.frame].cels[cel.cel];
        const bool background = static_cast<std::size_t>(to.layer) < file.layers.size() &&
                                file.layers[static_cast<std::size_t>(to.layer)].background;
        auto rgba = to_rgba(cel.pixels, to.width, to.height, 8, palette, transparent, background);
        if (!rgba) {
            return rgba.error();
        }
        to.rgba = std::move(rgba).value();
    }
    for (const Link& link : links) {
        if (link.to < 0 || link.to >= frame_count) {
            continue;
        }
        AsepriteCel& cel = file.frames[link.frame].cels[link.cel];
        for (const AsepriteCel& source : file.frames[static_cast<std::size_t>(link.to)].cels) {
            if (source.layer == cel.layer && !source.rgba.empty()) {
                const std::uint8_t opacity = cel.opacity;
                cel = source;
                cel.opacity = opacity;
                break;
            }
        }
    }
    return file;
}

int sheet_columns(int count) {
    return std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count)))));
}

Result<std::vector<bool>> aseprite_layers(const AsepriteFile& file, std::string_view form) {
    std::vector<bool> chosen(file.layers.size(), false);
    if (form.empty()) {
        for (std::size_t i = 0; i < file.layers.size(); ++i) {
            chosen[i] = shown(file, static_cast<int>(i));
        }
        return chosen;
    }
    for (std::size_t i = 0; i < file.layers.size(); ++i) {
        if (file.layers[i].name != form) {
            continue;
        }
        // The layer, or the group's layers that are visible within it.
        const int named = static_cast<int>(i);
        for (std::size_t j = 0; j < file.layers.size(); ++j) {
            const int layer = static_cast<int>(j);
            if (!within(file, layer, named)) {
                continue;
            }
            bool visible = true;
            for (int at = layer; at != named;
                 at = file.layers[static_cast<std::size_t>(at)].parent) {
                visible = visible && file.layers[static_cast<std::size_t>(at)].visible;
            }
            chosen[j] = visible;
        }
        return chosen;
    }
    std::string names;
    for (const AsepriteLayer& layer : file.layers) {
        names += (names.empty() ? "" : ", ") + layer.name;
    }
    return make_error(ErrorCode::NotFound,
                      "no layer named \"" + std::string(form) + "\"; the layers are " + names);
}

render::Image aseprite_frame(const AsepriteFile& file, int frame, const std::vector<bool>& layers) {
    render::Image image;
    image.width = static_cast<std::uint32_t>(file.width);
    image.height = static_cast<std::uint32_t>(file.height);
    image.pixels.assign(
        static_cast<std::size_t>(file.width) * static_cast<std::size_t>(file.height) * 4, 0);
    if (frame < 0 || static_cast<std::size_t>(frame) >= file.frames.size()) {
        return image;
    }
    // Cels in layer order, bottom first.
    std::vector<const AsepriteCel*> cels;
    for (const AsepriteCel& cel : file.frames[static_cast<std::size_t>(frame)].cels) {
        const auto layer = static_cast<std::size_t>(cel.layer);
        if (layer < layers.size() && layers[layer] && !cel.rgba.empty()) {
            cels.push_back(&cel);
        }
    }
    std::ranges::stable_sort(cels, {}, &AsepriteCel::layer);
    for (const AsepriteCel* cel : cels) {
        const AsepriteLayer& layer = file.layers[static_cast<std::size_t>(cel->layer)];
        const unsigned opacity = (static_cast<unsigned>(cel->opacity) * layer.opacity + 127) / 255;
        for (int y = 0; y < cel->height; ++y) {
            const int to_y = cel->y + y;
            if (to_y < 0 || to_y >= file.height) {
                continue;
            }
            for (int x = 0; x < cel->width; ++x) {
                const int to_x = cel->x + x;
                if (to_x < 0 || to_x >= file.width) {
                    continue;
                }
                const std::size_t from = ((at(y) * at(cel->width)) + at(x)) * 4;
                const std::size_t to =
                    ((static_cast<std::size_t>(to_y) * static_cast<std::size_t>(file.width)) +
                     static_cast<std::size_t>(to_x)) *
                    4;
                blend(&image.pixels[to], &cel->rgba[from], opacity);
            }
        }
    }
    return image;
}

Result<render::Image> aseprite_texture(const AsepriteFile& file, std::string_view form) {
    constexpr std::string_view kSlice = "slice/";
    if (form.starts_with(kSlice)) {
        const std::string_view name = form.substr(kSlice.size());
        for (const AsepriteSlice& slice : file.slices) {
            if (slice.name != name || slice.keys.empty()) {
                continue;
            }
            const AsepriteSliceKey& key = slice.keys.front();
            auto layers = aseprite_layers(file, "");
            const render::Image whole = aseprite_frame(file, key.frame, layers.value());
            const int x0 = std::clamp(key.x, 0, file.width);
            const int y0 = std::clamp(key.y, 0, file.height);
            const int x1 = static_cast<int>(
                std::clamp<std::int64_t>(std::int64_t{key.x} + key.width, x0, file.width));
            const int y1 = static_cast<int>(
                std::clamp<std::int64_t>(std::int64_t{key.y} + key.height, y0, file.height));
            if (x1 == x0 || y1 == y0) {
                return make_error(ErrorCode::InvalidArgument,
                                  "slice \"" + std::string(name) + "\" is off the canvas");
            }
            render::Image out;
            out.width = static_cast<std::uint32_t>(x1 - x0);
            out.height = static_cast<std::uint32_t>(y1 - y0);
            out.pixels.resize(static_cast<std::size_t>(out.width) * out.height * 4);
            for (int y = y0; y < y1; ++y) {
                std::memcpy(&out.pixels[static_cast<std::size_t>(y - y0) * out.width * 4],
                            &whole.pixels[((at(y) * at(file.width)) + at(x0)) * 4],
                            static_cast<std::size_t>(x1 - x0) * 4);
            }
            return out;
        }
        std::string names;
        for (const AsepriteSlice& slice : file.slices) {
            names += (names.empty() ? "" : ", ") + slice.name;
        }
        return make_error(ErrorCode::NotFound, "no slice named \"" + std::string(name) +
                                                   "\"; the slices are " +
                                                   (names.empty() ? std::string("none") : names));
    }
    auto layers = aseprite_layers(file, form);
    if (!layers) {
        return layers.error();
    }
    const int count = static_cast<int>(file.frames.size());
    const int columns = sheet_columns(count);
    const int rows = (count + columns - 1) / columns;
    if (static_cast<std::int64_t>(columns) * file.width > kMaxSide ||
        static_cast<std::int64_t>(rows) * file.height > kMaxSide) {
        return make_error(ErrorCode::InvalidArgument, "the sheet of " + std::to_string(count) +
                                                          " frames would be over 16384 "
                                                          "pixels a side");
    }
    render::Image sheet;
    sheet.width = static_cast<std::uint32_t>(columns * file.width);
    sheet.height = static_cast<std::uint32_t>(rows * file.height);
    sheet.pixels.assign(static_cast<std::size_t>(sheet.width) * sheet.height * 4, 0);
    for (int f = 0; f < count; ++f) {
        const render::Image frame = aseprite_frame(file, f, layers.value());
        const std::size_t left = at(f % columns) * at(file.width);
        const std::size_t top = at(f / columns) * at(file.height);
        for (int y = 0; y < file.height; ++y) {
            std::memcpy(&sheet.pixels[(((top + at(y)) * sheet.width) + left) * 4],
                        &frame.pixels[at(y) * at(file.width) * 4],
                        static_cast<std::size_t>(file.width) * 4);
        }
    }
    return sheet;
}

Result<SpriteFrames> aseprite_animations(const AsepriteFile& file, std::string_view form,
                                         const std::string& texture_path) {
    if (form.starts_with("slice/")) {
        return make_error(ErrorCode::InvalidArgument,
                          "a slice is a texture, not animations; name the file or a layer");
    }
    if (auto layers = aseprite_layers(file, form); !layers) {
        return layers.error();
    }
    const int count = static_cast<int>(file.frames.size());
    const int columns = sheet_columns(count);
    const int rows = (count + columns - 1) / columns;
    const int common = common_duration(file);
    const auto frame_of = [&](int index) {
        SpriteFrame frame;
        frame.texture = texture_path;
        frame.hframes = columns;
        frame.vframes = rows;
        frame.frame = index;
        frame.duration =
            static_cast<double>(file.frames[static_cast<std::size_t>(index)].duration_ms) / common;
        return frame;
    };
    SpriteFrames out;
    Animation all;
    all.fps = 1000.0 / common;
    for (int i = 0; i < count; ++i) {
        all.frames.push_back(frame_of(i));
    }
    std::size_t total = all.frames.size();
    for (const AsepriteTag& tag : file.tags) {
        Animation animation;
        animation.fps = all.fps;
        animation.loop = tag.repeat == 0;
        const std::vector<int> once = tag_frames(tag);
        const std::size_t added = once.size() * static_cast<std::size_t>(std::max(tag.repeat, 1));
        if (added > kMaxAnimationFrames - total) {
            return make_error(ErrorCode::InvalidArgument,
                              "tag \"" + tag.name + "\" plays too many frames");
        }
        total += added;
        animation.frames.reserve(added);
        for (int pass = 0; pass < std::max(tag.repeat, 1); ++pass) {
            for (const int index : once) {
                animation.frames.push_back(frame_of(index));
            }
        }
        out.animations.insert_or_assign(tag.name, std::move(animation));
    }
    out.animations.try_emplace("default", std::move(all));
    return out;
}

json::Value aseprite_info(const AsepriteFile& file) {
    json::Value out;
    out["width"] = file.width;
    out["height"] = file.height;
    out["color_depth"] = file.color_depth;
    json::Array durations;
    for (const AsepriteFrame& frame : file.frames) {
        durations.emplace_back(frame.duration_ms);
    }
    out["frames"] = static_cast<std::int64_t>(file.frames.size());
    out["durations_ms"] = std::move(durations);
    const int columns = sheet_columns(static_cast<int>(file.frames.size()));
    out["sheet"] =
        json::Array{json::Value(columns),
                    json::Value((static_cast<int>(file.frames.size()) + columns - 1) / columns)};
    json::Array layers;
    for (const AsepriteLayer& layer : file.layers) {
        json::Value item;
        item["name"] = layer.name;
        if (layer.group) {
            item["group"] = true;
        }
        if (!layer.visible) {
            item["visible"] = false;
        }
        if (layer.parent >= 0) {
            item["parent"] = file.layers[static_cast<std::size_t>(layer.parent)].name;
        }
        if (layer.opacity != 255) {
            item["opacity"] = static_cast<int>(layer.opacity);
        }
        layers.push_back(std::move(item));
    }
    out["layers"] = std::move(layers);
    json::Array tags;
    for (const AsepriteTag& tag : file.tags) {
        json::Value item;
        item["name"] = tag.name;
        item["from"] = tag.from;
        item["to"] = tag.to;
        item["direction"] = tag.direction;
        item["repeat"] = tag.repeat;
        tags.push_back(std::move(item));
    }
    out["tags"] = std::move(tags);
    json::Array slices;
    for (const AsepriteSlice& slice : file.slices) {
        json::Value item;
        item["name"] = slice.name;
        if (!slice.keys.empty()) {
            const AsepriteSliceKey& key = slice.keys.front();
            item["rect"] = json::Array{json::Value(key.x), json::Value(key.y),
                                       json::Value(key.width), json::Value(key.height)};
            if (key.has_center) {
                item["center"] =
                    json::Array{json::Value(key.center_x), json::Value(key.center_y),
                                json::Value(key.center_width), json::Value(key.center_height)};
            }
            if (key.has_pivot) {
                item["pivot"] = json::Array{json::Value(key.pivot_x), json::Value(key.pivot_y)};
            }
            if (slice.keys.size() > 1) {
                item["keys"] = static_cast<std::int64_t>(slice.keys.size());
            }
        }
        slices.push_back(std::move(item));
    }
    out["slices"] = std::move(slices);
    if (!file.notes.empty()) {
        json::Array notes;
        for (const std::string& note : file.notes) {
            notes.emplace_back(note);
        }
        out["notes"] = std::move(notes);
    }
    return out;
}

} // namespace slash::canvas
