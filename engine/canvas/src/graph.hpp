#pragma once

#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/render/particles.hpp"

#include <optional>
#include <vector>

namespace slash::canvas::detail {

void add_particle_graph_schema(json::Value& schema, bool list_ops);

[[nodiscard]] std::optional<json::ValidationError>
check_particle_graph_size(const json::Value& doc);

[[nodiscard]] std::vector<json::ValidationError>
compile_particle_graphs(const json::Value& doc, render::ParticleProgram* start,
                        render::ParticleProgram* process);

}
