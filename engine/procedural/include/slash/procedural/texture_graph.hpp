#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/shader.hpp"
#include "slash/render/texture_graph.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::jobs {
class Pool;
}

namespace slash::procedural {

struct GraphReader {
    std::function<Result<std::string>(std::string_view path)> text;
    std::function<Result<render::Image>(std::string_view path)> image;
    std::function<std::optional<render::GraphImage>(std::string_view path)> graph_image;
    std::function<Result<render::Image>(const json::Value& text, std::uint32_t width,
                                        std::uint32_t height)>
        text_image;
};

[[nodiscard]] json::Value text_stamp_schema();

struct GraphOutput {
    std::string name;
    std::uint32_t slot = 0;
    bool gray = false;
};

struct CompiledGraph {
    render::TextureGraphProgram program;
    std::vector<GraphOutput> outputs;
    std::vector<std::string> files;
};

[[nodiscard]] bool is_texture_graph(const json::Value& doc);

[[nodiscard]] json::Value texture_graph_schema();

[[nodiscard]] std::vector<json::ValidationError> validate_texture_graph(const json::Value& doc);

[[nodiscard]] Result<CompiledGraph> compile_texture_graph(const json::Value& doc,
                                                          const GraphReader& reader,
                                                          const json::Object& overrides = {});

[[nodiscard]] Result<json::Value> describe_texture_graph(const json::Value& doc,
                                                         const GraphReader& reader);

[[nodiscard]] Result<std::vector<render::Image>> bake_texture_graph(const CompiledGraph& graph,
                                                                    render::RenderDevice* device,
                                                                    jobs::Pool* pool = nullptr);

[[nodiscard]] render::Image graph_texels_image(const render::GraphTexels& texels,
                                               std::uint32_t width, std::uint32_t height,
                                               bool gray);

[[nodiscard]] Result<render::Image>
texture_graph_image(const json::Value& doc, std::string_view output, const GraphReader& reader,
                    render::RenderDevice* device = nullptr, jobs::Pool* pool = nullptr);

inline constexpr std::int64_t kMaxLiveGraphCost = 2048;

[[nodiscard]] Result<std::string>
texture_graph_shader(const json::Value& doc, const GraphReader& reader, render::ShaderType type,
                     std::span<const render::ShaderSource::Param> params = {});

void set_graph_device(render::RenderDevice* device);
[[nodiscard]] render::RenderDevice* graph_device();

}
