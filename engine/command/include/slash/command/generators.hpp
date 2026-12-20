#pragma once

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace slash::command {

struct ImageAsk {
    std::string prompt;
    std::string generator;
    std::uint64_t seed = 0;
    int width = 0;
    int height = 0;
};

struct ModelAsk {
    std::string prompt;
    std::string generator;
    int review = 0;
};

struct GeneratedImage {
    render::Image image;
    std::string asset_id;
};

struct GeneratedModel {
    std::string glb;
    std::string asset_id;
    json::Value reviews;
};

struct Generators {
    std::function<Result<GeneratedImage>(Session&, const render::Image& base,
                                         const std::string& parent_id, const ImageAsk&)>
        refine_image;
    std::function<Result<GeneratedImage>(Session&, const ImageAsk&)> draw_image;
    std::function<Result<std::string>(Session&, const render::Image&, std::string_view description)>
        add_image;
    std::function<Result<GeneratedModel>(Session&, const std::string& concept_id, const ModelAsk&)>
        make_model;
    std::function<Result<std::string>(Session&, std::string_view path, std::string_view bytes,
                                      std::string_view description,
                                      std::span<const std::string> tags)>
        keep_file;
};

void set_generators(Generators generators);
void clear_generators();
[[nodiscard]] const Generators* generators();

}
