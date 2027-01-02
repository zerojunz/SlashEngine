// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#pragma once

#include "slash/core/json_schema.hpp"
#include "slash/core/result.hpp"
#include "slash/render/device.hpp"
#include "slash/render/mesh.hpp"
#include "slash/world/components.hpp"
#include "slash/world/tree3d.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::asset {
class Assets;
}

namespace slash::scene3d {

using ModelReader = std::function<Result<std::string>(std::string_view path)>;

struct ModelImage {
    std::string path;
    render::Image image;
};

struct ModelMaterial {
    std::string name;
    world::Surface3D standard;
    int albedo_image = -1;
    int metallic_image = -1;
    int roughness_image = -1;
    int normal_image = -1;
    int emission_image = -1;
    int scatter_image = -1;
    int cavity_image = -1;
};

struct VertexWeights {
    std::array<std::uint16_t, 8> joints{};
    std::array<float, 8> weights{};

    friend bool operator==(const VertexWeights&, const VertexWeights&) = default;
};

struct SurfaceLod {
    float distance = 0.0F;
    std::vector<std::uint32_t> indices;
};

struct SurfaceBlendShape {
    std::vector<std::array<float, 3>> positions;
    std::vector<std::array<float, 3>> normals;
    std::vector<std::array<float, 3>> tangents;

    friend bool operator==(const SurfaceBlendShape&, const SurfaceBlendShape&) = default;
};

struct ModelSurface {
    std::vector<render::Vertex3D> vertices;
    std::vector<std::uint32_t> indices;
    int material = -1;
    std::vector<VertexWeights> weights;
    std::vector<SurfaceLod> lods{};                // NOLINT(readability-redundant-member-init)
    std::vector<SurfaceBlendShape> blend_shapes{}; // NOLINT(readability-redundant-member-init)
};

struct ModelMesh {
    std::string name;
    std::vector<ModelSurface> surfaces;
    std::vector<std::string> blend_shapes{}; // NOLINT(readability-redundant-member-init)
    std::vector<float> blend_weights{};      // NOLINT(readability-redundant-member-init)
};

struct ModelPart {
    std::string node;
    std::size_t mesh = 0;
    world::Affine3D transform;
    int node_index = -1;
    int skin = -1;
};

struct ModelNode {
    std::string name;
    std::string file_name;
    int parent = -1;
    Vec3 position;
    Quat rotation;
    Vec3 scale{1.0F, 1.0F, 1.0F};
    int file_index = -1;
};

struct ModelSkin {
    std::string name;
    std::vector<std::size_t> joints;
    std::vector<world::Affine3D> inverse_binds;
};

enum class NodeProperty : std::uint8_t { Position, Rotation, Scale };

struct NodeTrack {
    std::size_t node = 0;
    NodeProperty property = NodeProperty::Position;
    bool step = false;
    bool loop_wrap = true;
    std::vector<float> times;
    std::vector<std::array<float, 4>> values;
};

struct BlendShapeTrack {
    std::size_t node = 0;
    std::string shape;
    bool step = false;
    bool loop_wrap = true;
    std::vector<float> times;
    std::vector<float> values;
};

struct ModelAnimation {
    std::string name;
    double length = 0.0;
    bool loop = false;
    std::vector<NodeTrack> tracks;
    std::vector<BlendShapeTrack> blend_tracks{}; // NOLINT(readability-redundant-member-init)
    double frame_rate = 0.0;
};

struct ModelCollision {
    std::string node;
    int node_index = -1;
    bool convex = false;
    std::vector<Vec3> points;
    std::vector<std::uint32_t> indices;
};

struct Model {
    std::vector<ModelMesh> meshes;
    std::vector<ModelMaterial> materials;
    std::vector<ModelImage> images;
    std::vector<ModelPart> parts;
    std::vector<ModelNode> nodes;
    std::vector<ModelSkin> skins;
    std::vector<ModelAnimation> animations;
    std::vector<ModelCollision> collision{}; // NOLINT(readability-redundant-member-init)
};

void apply_import_hints(Model& model);

void generate_lods(ModelSurface& surface, std::span<const world::Affine3D> bones = {},
                   float normal_merge_angle = 20.0F);

[[nodiscard]] std::uint32_t pick_lod(std::span<const SurfaceLod> lods, float model_scale,
                                     float distance, float threshold);

[[nodiscard]] bool is_model_path(std::string_view path);

[[nodiscard]] Result<Model> load_model(std::string_view bytes, std::string_view path,
                                       const ModelReader& read);

[[nodiscard]] Result<std::string> write_gltf(const Model& model, std::string_view path);
[[nodiscard]] Result<std::string> write_glb(const Model& model, std::string_view path,
                                            const ModelReader& read);

[[nodiscard]] std::vector<json::ValidationError>
check_model(std::string_view bytes, std::string_view path, const ModelReader& read);

struct Bounds {
    Vec3 min;
    Vec3 max;
};
[[nodiscard]] Bounds bounds(const Model& model);

struct ModelSummary {
    Bounds bounds;
    Vec3 pivot;
    std::size_t triangles = 0;
    std::vector<std::string> materials;
    struct Part {
        std::string name;
        Bounds bounds;
        std::vector<std::string> materials;
        std::size_t triangles = 0;
    };
    std::vector<Part> parts;
    struct Point {
        std::string name;
        std::string part;
        Vec3 position;
        Vec3 rotation;
    };
    std::vector<Point> points;
    std::vector<std::string> animations;
    std::vector<std::string> blend_shapes{}; // NOLINT(readability-redundant-member-init)
    struct Collision {
        std::string name;
        bool convex = false;
        std::size_t points = 0;
        std::size_t triangles = 0;
    };
    std::vector<Collision> collision{}; // NOLINT(readability-redundant-member-init)
};
[[nodiscard]] ModelSummary summarize(const Model& model);

[[nodiscard]] json::Value model_checks_schema();

[[nodiscard]] std::vector<json::ValidationError> check_model_against(const Model& model,
                                                                     const json::Value& checks);

[[nodiscard]] std::size_t model_bytes(const Model& model);

void add_asset_types(asset::Assets& assets);

}
