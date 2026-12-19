#pragma once

#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"

#include <map>
#include <span>
#include <string>
#include <vector>

namespace slash::scene3d {

[[nodiscard]] float sample_blend_track(const BlendShapeTrack& track, double time, double length,
                                       bool loop);

[[nodiscard]] std::map<std::string, float>
blend_shape_weights(const Model& model, std::span<const ClipSample> clips,
                    const std::map<std::string, float>& set, const ModelLoader& load);

[[nodiscard]] std::vector<float> mesh_weights(const ModelMesh& mesh,
                                              const std::map<std::string, float>& weights);

[[nodiscard]] bool any_blend(std::span<const float> weights);

void blend_vertices(const ModelSurface& surface, std::span<const float> weights,
                    std::vector<render::Vertex3D>& out);

}
