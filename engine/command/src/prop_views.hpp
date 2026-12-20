#pragma once

#include "portrait.hpp"

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::command::prop {

enum class PropView : std::uint8_t { Side, Top, ThreeQuarter, Isometric };

struct PropViewImage {
    render::Image image;
    Vec2 ground_px;
};

struct PropPixelArt {
    int colors = 16;
    bool outline = true;
};

struct PropTwoDRequest {
    std::vector<PropView> views{PropView::Side};
    float pixels_per_meter = 64.0F;
    bool flat = false;
    std::optional<PropPixelArt> pixel_art{}; // NOLINT(readability-redundant-member-init)
};

[[nodiscard]] std::string_view prop_view_name(PropView view);
[[nodiscard]] std::optional<PropView> parse_prop_view(std::string_view name);

[[nodiscard]] json::Value two_d_schema();
[[nodiscard]] Result<PropTwoDRequest> read_two_d_request(const json::Value* two_d, std::string& at);

[[nodiscard]] Result<PropViewImage>
draw_prop_view_placed(Session& host, const std::string& model_path, PropView view,
                      float pixels_per_meter, bool flat, Vec4 background = {0.0F, 0.0F, 0.0F, 0.0F},
                      const portrait::Files& extra_files = {});

[[nodiscard]] Result<render::Image> draw_prop_view(Session& host, const std::string& model_path,
                                                   PropView view, float pixels_per_meter, bool flat,
                                                   Vec4 background = {0.0F, 0.0F, 0.0F, 0.0F},
                                                   const portrait::Files& extra_files = {});

void apply_prop_pixel_art(render::Image& image, const PropPixelArt& pixel_art);

[[nodiscard]] Result<std::string> prop_prefab_2d(const Session& session,
                                                 const std::string& texture_path,
                                                 const PropViewImage& view_image, bool pixel_art,
                                                 const std::string& file,
                                                 const portrait::Files& extra_files = {});

[[nodiscard]] json::Value prop_sheet_params_schema();
[[nodiscard]] Reply prop_sheet(Session& session, const json::Value& params);

}
