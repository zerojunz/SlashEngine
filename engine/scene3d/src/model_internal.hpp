// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/render/mesh.hpp"
#include "slash/scene3d/model.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

struct Problems {
    std::vector<json::ValidationError>* out = nullptr;

    void add(std::string message) const {
        if (out != nullptr) {
            out->push_back({"", std::move(message)});
        }
    }
};

using NameSet = std::set<std::string, std::less<>>;

void add_model(Model& into, const Model& from, int parent, const world::Affine3D& place,
               std::set<std::string, std::less<>>& taken);

std::string unique_name(NameSet& taken, std::string_view name, bool animation = false);

NameSet node_names();

bool loops_by_name(std::string_view name);

float linear_to_srgb(float c);

std::optional<std::string> normalized(std::string_view path);

struct Triangles {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<VertexWeights> weights;
    std::vector<std::uint32_t> origins;
};

Triangles deindexed(const Triangles& in);

std::vector<SurfaceBlendShape> follow_origins(const std::vector<SurfaceBlendShape>& shapes,
                                              const std::vector<std::uint32_t>& origins);

void reindex(Triangles& triangles);

Vec3 position_of(const render::Vertex3D& v);

struct PlacedPoint {
    Vec3 position;
    Vec3 normal;
};
PlacedPoint place_point(const render::Vertex3D& vertex, const world::Affine3D& to_model,
                        const world::Affine3D& inverse);

void flat_normals(Triangles& triangles);

void generate_tangents(Triangles& triangles);

render::Vertex3D dummy_tangent(render::Vertex3D vertex);
void dummy_tangents(Triangles& triangles);

Result<Model> load_obj(std::string_view bytes, std::string_view path, const ModelReader& read,
                       std::vector<json::ValidationError>* problems);

Result<Model> load_fbx(std::string_view bytes, std::string_view path, const ModelReader& read,
                       std::vector<json::ValidationError>* problems);

}
