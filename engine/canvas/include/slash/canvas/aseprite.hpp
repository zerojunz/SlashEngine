#pragma once

#include "slash/canvas/sprite_frames.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slash::canvas {

inline constexpr std::string_view kAsepriteSuffix = ".aseprite";
inline constexpr std::string_view kAseSuffix = ".ase";

struct AsepriteLayer {
    std::string name;
    bool visible = true;
    bool group = false;
    bool background = false;
    int level = 0;
    int parent = -1;
    std::uint8_t opacity = 255;
    int blend_mode = 0;
};

struct AsepriteCel {
    int layer = 0;
    int x = 0;
    int y = 0;
    std::uint8_t opacity = 255;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

struct AsepriteFrame {
    int duration_ms = 100;
    std::vector<AsepriteCel> cels;
};

struct AsepriteTag {
    std::string name;
    int from = 0;
    int to = 0;
    std::string direction = "forward";
    int repeat = 0;
};

struct AsepriteSliceKey {
    int frame = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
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
    int color_depth = 32;
    std::vector<AsepriteLayer> layers;
    std::vector<AsepriteFrame> frames;
    std::vector<AsepriteTag> tags;
    std::vector<AsepriteSlice> slices;
    std::vector<std::string> notes;
};

[[nodiscard]] Result<AsepriteFile> parse_aseprite(std::string_view bytes);

[[nodiscard]] int sheet_columns(int count);

[[nodiscard]] Result<std::vector<bool>> aseprite_layers(const AsepriteFile& file,
                                                        std::string_view form);
[[nodiscard]] render::Image aseprite_frame(const AsepriteFile& file, int frame,
                                           const std::vector<bool>& layers);
[[nodiscard]] Result<render::Image> aseprite_texture(const AsepriteFile& file,
                                                     std::string_view form);
[[nodiscard]] Result<SpriteFrames> aseprite_animations(const AsepriteFile& file,
                                                       std::string_view form,
                                                       const std::string& texture_path);
[[nodiscard]] json::Value aseprite_info(const AsepriteFile& file);

}
