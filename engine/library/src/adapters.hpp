#pragma once

#include "slash/ai/config.hpp"
#include "slash/core/result.hpp"
#include "slash/library/generator.hpp"
#include "slash/render/device.hpp"

#include <array>
#include <memory>
#include <string_view>

namespace slash::library::detail {

inline constexpr std::array<std::string_view, 10> kHttpTypes = {
    "automatic1111", "elevenlabs-music", "elevenlabs-sound", "fal-trellis",  "gemini-image",
    "meshy-rig",     "openai-image",     "openai-speech",    "stability-3d", "stability-audio"};

[[nodiscard]] std::string_view default_model(std::string_view type) noexcept;

[[nodiscard]] Result<std::shared_ptr<Generator>>
make_http_generator(const ai::GeneratorConfig& config, const GeneratorOptions& options);

[[nodiscard]] render::Image fit_image(const render::Image& image, int width, int height);

}
