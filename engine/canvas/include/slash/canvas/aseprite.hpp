#pragma once

#include "slash/canvas/sprite_frames.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Aseprite files (.aseprite, .ase): a sprite's layers, frames, tags and slices, read as textures
// and animations, so a game uses the artist's file as it is and picks up each save.
//
// As a texture, "hero.aseprite" is a sheet of every frame, its visible layers drawn over each
// other, the frames in rows of sheet_columns (canvas size each, left to right, then down).
// "hero.aseprite::Body" is the sheet of one layer, or one group's layers; "hero.aseprite::slice/
// Sword" is a slice's rectangle in the frame of its first key. As a .frames.json would be, the
// file is animations: one per tag (its frames in its direction, played its repeat count, or
// looping when that is 0), plus "default" with every frame, each frame for its own duration.
// "hero.aseprite::Body" as animations plays that layer's sheet.
namespace slash::canvas {

inline constexpr std::string_view kAsepriteSuffix = ".aseprite";
inline constexpr std::string_view kAseSuffix = ".ase";

struct AsepriteLayer {
    std::string name;
    bool visible = true;
    bool group = false;
    bool background = false;
    int level = 0;   // how deep in groups, from 0
    int parent = -1; // the group it is in, by index, or -1
    std::uint8_t opacity = 255;
    int blend_mode = 0; // Aseprite's: 0 normal; others draw as normal
};

// A cel: one layer's pixels in one frame, at x, y on the canvas.
struct AsepriteCel {
    int layer = 0;
    int x = 0;
    int y = 0;
    std::uint8_t opacity = 255;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba; // straight alpha
};

struct AsepriteFrame {
    int duration_ms = 100;
    std::vector<AsepriteCel> cels;
};

struct AsepriteTag {
    std::string name;
    int from = 0;
    int to = 0;
    std::string direction = "forward"; // "reverse", "pingpong" or "pingpong_reverse"
    int repeat = 0;                    // times it plays; 0 forever
};

struct AsepriteSliceKey {
    int frame = 0; // from this frame on
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    // Its nine-patch center, within it, when the slice has one.
    bool has_center = false;
    int center_x = 0;
    int center_y = 0;
    int center_width = 0;
    int center_height = 0;
    bool has_pivot = false;
    int pivot_x = 0;
    int pivot_y = 0;
};

struct AsepriteSlice {
    std::string name;
    std::vector<AsepriteSliceKey> keys;
};

struct AsepriteFile {
    int width = 0;
    int height = 0;
    int color_depth = 32; // bits per pixel: 32 RGBA, 16 grayscale, 8 indexed
    std::vector<AsepriteLayer> layers;
    std::vector<AsepriteFrame> frames;
    std::vector<AsepriteTag> tags;
    std::vector<AsepriteSlice> slices;
    // What the file holds that is read as something simpler, such as a blend mode drawn as
    // normal or a tilemap layer left out.
    std::vector<std::string> notes;
};

// Reads an Aseprite file's bytes. Fails on anything that isn't one, or is cut short.
[[nodiscard]] Result<AsepriteFile> parse_aseprite(std::string_view bytes);

// Columns of a sheet of count frames: as square as it can be.
[[nodiscard]] int sheet_columns(int count);

// The layers a form names ("" all visible layers; a layer or group name), or an error naming
// the layers there are.
[[nodiscard]] Result<std::vector<bool>> aseprite_layers(const AsepriteFile& file,
                                                        std::string_view form);
// One frame, the chosen layers drawn bottom to top.
[[nodiscard]] render::Image aseprite_frame(const AsepriteFile& file, int frame,
                                           const std::vector<bool>& layers);
// The texture a path names: the sheet of its layers, or a slice ("slice/<name>").
[[nodiscard]] Result<render::Image> aseprite_texture(const AsepriteFile& file,
                                                     std::string_view form);
// The animations a path names: its tags and "default", over the sheet at texture_path.
[[nodiscard]] Result<SpriteFrames> aseprite_animations(const AsepriteFile& file,
                                                       std::string_view form,
                                                       const std::string& texture_path);
// What the file holds, for aseprite.info: size, frames, layers, tags, slices and notes.
[[nodiscard]] json::Value aseprite_info(const AsepriteFile& file);

} // namespace slash::canvas
