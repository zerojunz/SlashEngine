#include "slash/command/generators.hpp"

#include "slash/canvas/sprite_sheet.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

constexpr int kPaletteColors = 32;
constexpr std::uint64_t kSeedStride = 16;

std::optional<Generators>& slot() {
    static std::optional<Generators> stored;
    return stored;
}

std::string make_prompt(const ImageRefineConfig& config, std::string_view fallback_prompt,
                        std::string_view label) {
    std::string base = config.prompt.empty() ? std::string(fallback_prompt) : config.prompt;
    if (label.empty()) {
        return base;
    }
    if (base.empty()) {
        return std::string(label);
    }
    return base + ", " + std::string(label);
}

std::string format_overlap(float value) {
    const int thousandths = static_cast<int>(std::lround(std::clamp(value, 0.0F, 1.0F) * 1000.0F));
    const int whole = thousandths / 1000;
    const int frac = thousandths % 1000;
    std::string out = std::to_string(whole) + ".";
    if (frac < 100) {
        out += '0';
    }
    if (frac < 10) {
        out += '0';
    }
    out += std::to_string(frac);
    return out;
}

struct RefineOutcome {
    render::Image image;
    std::string asset_id;
    bool refined = false;
};

Result<RefineOutcome> refine_one(Session& session, const render::Image& render,
                                 const render::Image& base, const std::string& parent_id,
                                 const ImageRefineConfig& config, std::string_view prompt,
                                 std::string_view label, std::uint64_t seed,
                                 ImageRefineStats& stats) {
    const Generators* hook = generators();
    if (hook == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "AI refinement needs the asset library's commands");
    }
    float last_overlap = 0.0F;
    for (int attempt = 0; attempt <= config.review; ++attempt) {
        ImageAsk ask;
        ask.prompt = std::string(prompt);
        ask.generator = config.generator;
        ask.seed = seed + static_cast<std::uint64_t>(attempt);
        ask.width = static_cast<int>(render.width);
        ask.height = static_cast<int>(render.height);
        auto made = hook->refine_image(session, base, parent_id, ask);
        if (!made) {
            return made.error();
        }
        const float overlap = canvas::silhouette_overlap(made.value().image, render);
        if (overlap >= config.min_overlap) {
            render::Image result_image = std::move(made.value().image);
            const std::vector<canvas::Rgba> palette = canvas::palette_of(render, kPaletteColors);
            if (!palette.empty()) {
                canvas::quantize(result_image, palette);
            }
            ++stats.refined;
            return RefineOutcome{.image = std::move(result_image),
                                 .asset_id = std::move(made.value().asset_id),
                                 .refined = true};
        }
        last_overlap = overlap;
        if (attempt < config.review) {
            ++stats.retried;
        }
    }
    ++stats.kept_render;
    stats.warnings.push_back(std::string(label) + ": kept render (silhouette overlap " +
                             format_overlap(last_overlap) + " < " +
                             format_overlap(config.min_overlap) + ")");
    return RefineOutcome{.image = render, .asset_id = {}, .refined = false};
}

}

json::Value ImageRefineStats::to_json() const {
    return json::Object{{"refined", refined}, {"retried", retried}, {"kept_render", kept_render}};
}

json::Value ai_schema(AiSchema kind) {
    const bool props = kind != AiSchema::CharacterSheet;
    json::Value image_options = json::Object{
        {"type", "object"},
        {"additionalProperties", false},
        {"properties",
         json::Object{
             {"generator", json::Object{{"type", "string"}, {"minLength", 1}}},
             {"prompt", json::Object{{"type", "string"}}},
             {"min_overlap", json::Object{{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
             {"review", json::Object{{"type", "integer"}, {"minimum", 0}, {"maximum", 8}}}}}};
    json::Value images = json::Object{
        {"description",
         props ? "Refine rendered 2D prop and sheet views with an image generator."
               : "Refine rendered sheet views and sprite frames with an image generator."},
        {"oneOf", json::Array{json::Object{{"type", "boolean"}}, std::move(image_options)}}};
    json::Object fields;
    fields.emplace("images", std::move(images));
    if (kind == AiSchema::CharacterSheet) {
        json::Value look_options = json::Object{
            {"type", "object"},
            {"additionalProperties", false},
            {"properties",
             json::Object{
                 {"brief", json::Object{{"type", "string"}}},
                 {"role", json::Object{{"type", "string"}}},
                 {"attempts", json::Object{{"type", "integer"}, {"minimum", 1}, {"maximum", 4}}}}}};
        fields.emplace(
            "look",
            json::Object{
                {"description",
                 "Draft look-only color, material and face mark edits with character.draft."},
                {"oneOf",
                 json::Array{json::Object{{"type", "boolean"}}, std::move(look_options)}}});
    }
    if (kind == AiSchema::PropGenerate) {
        json::Value recipe_options = json::Object{
            {"type", "object"},
            {"additionalProperties", false},
            {"properties",
             json::Object{
                 {"role", json::Object{{"type", "string"}}},
                 {"attempts", json::Object{{"type", "integer"}, {"minimum", 1}, {"maximum", 4}}}}}};
        fields.emplace(
            "recipe",
            json::Object{{"description", "Draft prop parts from the brief with prop.draft."},
                         {"oneOf", json::Array{json::Object{{"type", "boolean"}},
                                               std::move(recipe_options)}}});
        json::Value paint_options =
            json::Object{{"type", "object"},
                         {"additionalProperties", false},
                         {"properties", json::Object{{"role", json::Object{{"type", "string"}}}}}};
        fields.emplace(
            "paint",
            json::Object{
                {"description", "Draft a .paint.json layer stack from the brief with paint.draft."},
                {"oneOf",
                 json::Array{json::Object{{"type", "boolean"}}, std::move(paint_options)}}});
        json::Value model_options = json::Object{
            {"type", "object"},
            {"additionalProperties", false},
            {"properties",
             json::Object{{"generator", json::Object{{"type", "string"}, {"minLength", 1}}},
                          {"review", json::Object{{"type", "integer"},
                                                  {"minimum", 0},
                                                  {"maximum", 5},
                                                  {"default", 1}}}}}};
        fields.emplace(
            "model",
            json::Object{
                {"description",
                 "Generate the prop's .glb with an image-to-model generator, then clean it up to "
                 "the storyboard triangle budget with a ground pivot and convex collision."},
                {"oneOf",
                 json::Array{json::Object{{"type", "boolean"}}, std::move(model_options)}}});
    }
    return json::Object{
        {"type", "object"},
        {"description", props ? "Optional AI refinement for generated prop outputs."
                              : "Optional AI refinement for generated character outputs."},
        {"additionalProperties", false},
        {"properties", std::move(fields)}};
}

Result<std::optional<ImageRefineConfig>> parse_ai_images(const json::Value& params) {
    const json::Value* ai = params.find("ai");
    if (ai == nullptr) {
        return std::optional<ImageRefineConfig>{};
    }
    const json::Value* images = ai->find("images");
    if (images == nullptr) {
        return std::optional<ImageRefineConfig>{};
    }
    if (images->is_bool()) {
        if (!images->as_bool()) {
            return std::optional<ImageRefineConfig>{};
        }
        if (generators() == nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "AI refinement needs the asset library's commands");
        }
        return std::optional<ImageRefineConfig>{ImageRefineConfig{}};
    }
    if (generators() == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "AI refinement needs the asset library's commands");
    }
    ImageRefineConfig config;
    if (const json::Value* generator = images->find("generator"); generator != nullptr) {
        config.generator = generator->as_string();
    }
    if (const json::Value* prompt = images->find("prompt"); prompt != nullptr) {
        config.prompt = prompt->as_string();
    }
    if (const json::Value* min_overlap = images->find("min_overlap"); min_overlap != nullptr) {
        config.min_overlap = static_cast<float>(min_overlap->as_double());
    }
    if (const json::Value* review = images->find("review"); review != nullptr) {
        config.review = static_cast<int>(review->as_int());
    }
    return std::optional<ImageRefineConfig>{std::move(config)};
}

Result<std::optional<ModelGenerateConfig>> parse_ai_model(const json::Value& params) {
    const json::Value* ai = params.find("ai");
    if (ai == nullptr) {
        return std::optional<ModelGenerateConfig>{};
    }
    const json::Value* model = ai->find("model");
    if (model == nullptr) {
        return std::optional<ModelGenerateConfig>{};
    }
    if (model->is_bool()) {
        if (!model->as_bool()) {
            return std::optional<ModelGenerateConfig>{};
        }
        if (generators() == nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "AI refinement needs the asset library's commands");
        }
        return std::optional<ModelGenerateConfig>{ModelGenerateConfig{}};
    }
    if (generators() == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "AI refinement needs the asset library's commands");
    }
    ModelGenerateConfig config;
    if (const json::Value* generator = model->find("generator"); generator != nullptr) {
        config.generator = generator->as_string();
    }
    if (const json::Value* review = model->find("review"); review != nullptr) {
        config.review = static_cast<int>(review->as_int());
    }
    return std::optional<ModelGenerateConfig>{std::move(config)};
}

Result<render::Image> refine_rendered_image(Session& session, const render::Image& render,
                                            const ImageRefineConfig& config,
                                            std::string_view fallback_prompt,
                                            std::string_view label, std::uint64_t seed,
                                            ImageRefineStats& stats) {
    if (session.dry_running()) {
        return render;
    }
    const Generators* hook = generators();
    if (hook == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "AI refinement needs the asset library's commands");
    }
    const std::string prompt = make_prompt(config, fallback_prompt, label);
    auto added = hook->add_image(session, render, label.empty() ? prompt : label);
    if (!added) {
        return added.error();
    }
    auto outcome =
        refine_one(session, render, render, added.value(), config, prompt, label, seed, stats);
    if (!outcome) {
        return outcome.error();
    }
    return std::move(outcome.value().image);
}

Result<std::vector<render::Image>>
refine_animation_frames(Session& session, const std::vector<render::Image>& renders,
                        const ImageRefineConfig& config, std::string_view fallback_prompt,
                        std::string_view animation_label, std::uint64_t base_seed,
                        ImageRefineStats& stats) {
    if (session.dry_running()) {
        return renders;
    }
    const Generators* hook = generators();
    if (hook == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "AI refinement needs the asset library's commands");
    }
    std::vector<render::Image> out;
    out.reserve(renders.size());
    std::string prev_id;
    for (std::size_t i = 0; i < renders.size(); ++i) {
        const render::Image& render = renders[i];
        const std::string label = std::string(animation_label) + " frame " + std::to_string(i);
        const std::string prompt = make_prompt(config, fallback_prompt, label);
        auto added = hook->add_image(session, render, label);
        if (!added) {
            return added.error();
        }
        const render::Image& base = i > 0 ? out[i - 1] : render;
        const std::string& parent_id = i > 0 ? prev_id : added.value();
        const std::uint64_t frame_seed = base_seed + (static_cast<std::uint64_t>(i) * kSeedStride);
        auto outcome =
            refine_one(session, render, base, parent_id, config, prompt, label, frame_seed, stats);
        if (!outcome) {
            return outcome.error();
        }
        prev_id = outcome.value().refined ? std::move(outcome.value().asset_id)
                                          : std::move(added.value());
        out.push_back(std::move(outcome.value().image));
    }
    return out;
}

void set_generators(Generators generators) {
    slot() = std::move(generators);
}

void clear_generators() {
    slot().reset();
}

const Generators* generators() {
    std::optional<Generators>& stored = slot();
    return stored ? &*stored : nullptr;
}

}
