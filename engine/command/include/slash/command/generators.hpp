#pragma once

#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/render/image.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

struct ImageRefineConfig {
    std::string generator;
    std::string prompt;
    float min_overlap = 0.8F;
    int review = 2;
};

struct ModelGenerateConfig {
    std::string generator{}; // NOLINT(readability-redundant-member-init)
    int review = 1;
};

struct ImageRefineStats {
    int refined = 0;
    int retried = 0;
    int kept_render = 0;
    std::vector<std::string> warnings;

    [[nodiscard]] json::Value to_json() const;
};

enum class AiSchema : std::uint8_t { ImagesOnly, PropGenerate, CharacterSheet };

[[nodiscard]] json::Value ai_schema(AiSchema kind);

[[nodiscard]] Result<std::optional<ImageRefineConfig>> parse_ai_images(const json::Value& params);
[[nodiscard]] Result<std::optional<ModelGenerateConfig>> parse_ai_model(const json::Value& params);

[[nodiscard]] Result<render::Image>
refine_rendered_image(Session& session, const render::Image& render,
                      const ImageRefineConfig& config, std::string_view fallback_prompt,
                      std::string_view label, std::uint64_t seed, ImageRefineStats& stats);

[[nodiscard]] Result<std::vector<render::Image>>
refine_animation_frames(Session& session, const std::vector<render::Image>& renders,
                        const ImageRefineConfig& config, std::string_view fallback_prompt,
                        std::string_view animation_label, std::uint64_t base_seed,
                        ImageRefineStats& stats);

void set_generators(Generators generators);
void clear_generators();
[[nodiscard]] const Generators* generators();

}
