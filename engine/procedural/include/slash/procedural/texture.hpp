#pragma once

#include "slash/asset/assets.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/procedural/gradient.hpp"
#include "slash/procedural/noise.hpp"
#include "slash/render/device.hpp"
#include "slash/world/world.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace slash::procedural {

inline constexpr std::string_view kTextureSuffix = ".texture.json";

struct NoiseTexture2D {
    int width = 512;
    int height = 512;
    bool invert = false;
    bool in_3d_space = false;
    bool seamless = false;
    float seamless_blend_skirt = 0.1F;
    bool as_normal_map = false;
    float bump_strength = 8.0F;
    bool normalize = true;
    std::optional<Gradient> color_ramp;
    NoiseSettings noise;
};

struct GradientTexture1D {
    int width = 256;
    Gradient gradient;
};

enum class GradientFill : std::uint8_t { Linear, Radial, Square };
enum class GradientRepeat : std::uint8_t { None, Repeat, Mirror };

struct GradientTexture2D {
    int width = 64;
    int height = 64;
    GradientFill fill = GradientFill::Linear;
    Vec2 fill_from{0.0F, 0.0F};
    Vec2 fill_to{1.0F, 0.0F};
    GradientRepeat repeat = GradientRepeat::None;
    Gradient gradient;
};

using ProceduralTexture = std::variant<NoiseTexture2D, GradientTexture1D, GradientTexture2D>;

[[nodiscard]] json::Value texture_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_texture(const json::Value& doc);

[[nodiscard]] Result<ProceduralTexture> parse_texture(const json::Value& doc);

[[nodiscard]] json::Value texture_to_json(const ProceduralTexture& texture);

[[nodiscard]] render::Image make_image(const ProceduralTexture& texture);

[[nodiscard]] bool is_texture_path(std::string_view path);

Result<std::string> make_texture(world::World& world, std::string_view name, render::Image image);

[[nodiscard]] Result<render::Image> decode_texture(std::string_view path, std::string_view bytes);
[[nodiscard]] Result<render::Image>
decode_texture(std::string_view path, std::string_view bytes,
               const std::function<Result<std::string>(std::string_view path)>& read,
               render::RenderDevice* device);

[[nodiscard]] Result<render::Image> load_texture(asset::Assets& assets, std::string_view path,
                                                 std::string_view text);

[[nodiscard]] std::vector<std::uint8_t> noise_image(const Noise& noise, int width, int height,
                                                    bool invert, bool in_3d_space, bool normalize,
                                                    bool seamless, float blend_skirt = 0.1F);

void bump_to_normal_map(render::Image& image, float bump_scale);

}
