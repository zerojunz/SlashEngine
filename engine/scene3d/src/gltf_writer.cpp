// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.
#include "model_internal.hpp"

#include "slash/core/json.hpp"
#include "slash/core/text.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/blend_shapes.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/scene3d/skeleton.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

constexpr int kFloat = 5126;
constexpr int kUnsignedInt = 5125;
constexpr int kUnsignedShort = 5123;
constexpr int kUnsignedByte = 5121;
constexpr int kArrayBuffer = 34962;
constexpr int kElementArrayBuffer = 34963;

float srgb_to_linear(float c) {
    return c < 0.04045F
               ? c * (1.0F / 12.92F)
               : static_cast<float>(std::pow((static_cast<double>(c) + 0.055) / 1.055, 2.4));
}

json::Array linear_color(const Vec4& srgb, bool alpha) {
    json::Array out{srgb_to_linear(srgb.x), srgb_to_linear(srgb.y), srgb_to_linear(srgb.z)};
    if (alpha) {
        out.emplace_back(srgb.w);
    }
    return out;
}

std::string relative_uri(std::string_view folder, std::string_view path) {
    std::vector<std::string_view> from;
    std::vector<std::string_view> to;
    const auto split = [](std::string_view text, std::vector<std::string_view>& parts) {
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t slash = std::min(text.find('/', start), text.size());
            parts.push_back(text.substr(start, slash - start));
            start = slash + 1;
        }
    };
    split(folder, from);
    split(path, to);
    std::size_t same = 0;
    while (same < from.size() && same + 1 < to.size() && from[same] == to[same]) {
        ++same;
    }
    std::string relative;
    for (std::size_t i = same; i < from.size(); ++i) {
        relative += "../";
    }
    for (std::size_t i = same; i < to.size(); ++i) {
        relative += to[i];
        if (i + 1 < to.size()) {
            relative += '/';
        }
    }
    std::string uri;
    constexpr std::string_view kHex = "0123456789ABCDEF";
    for (const char c : relative) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isalnum(byte) != 0 || c == '/' || c == '-' || c == '.' || c == '_' || c == '~') {
            uri += c;
        } else {
            uri += '%';
            uri += kHex[byte >> 4U];
            uri += kHex[byte & 0xFU];
        }
    }
    return uri;
}

template <typename T>
void append(std::string& bin, const std::vector<T>& values) {
    const std::size_t at = bin.size();
    bin.resize(at + (values.size() * sizeof(T)));
    if (!values.empty()) {
        std::memcpy(bin.data() + at, values.data(), values.size() * sizeof(T));
    }
}

json::Array numbers(const Vec3& v) {
    return {v.x, v.y, v.z};
}

std::string path_of(NodeProperty property) {
    switch (property) {
    case NodeProperty::Position:
        return "translation";
    case NodeProperty::Rotation:
        return "rotation";
    case NodeProperty::Scale:
        break;
    }
    return "scale";
}

bool weighted(const ModelMesh& mesh) {
    return std::ranges::all_of(mesh.surfaces, [](const ModelSurface& surface) {
        return surface.weights.size() == surface.vertices.size();
    });
}

struct Writer {
    const Model& model;
    std::string folder;
    json::Value document;
    std::string bin;
    std::map<std::string, int, std::less<>> image_paths;
    std::map<int, int> model_images;
    std::map<std::tuple<int, int, int, int>, int> samplers;
    std::map<std::pair<int, int>, int> textures;
    std::vector<std::string> extensions;
    const ModelReader* read = nullptr;

    void uses(std::string_view extension) {
        if (std::ranges::find(extensions, extension) == extensions.end()) {
            extensions.emplace_back(extension);
        }
    }

    int add(std::string_view key, json::Value item) {
        json::Value& list = document[key];
        if (list.is_null()) {
            list = json::Array{};
        }
        list.push_back(std::move(item));
        return static_cast<int>(list.size()) - 1;
    }

    int view(std::string_view bytes, int target) {
        while (bin.size() % 4 != 0) {
            bin.push_back('\0');
        }
        json::Value out = json::Object{};
        out["buffer"] = 0;
        out["byteOffset"] = static_cast<std::int64_t>(bin.size());
        out["byteLength"] = static_cast<std::int64_t>(bytes.size());
        if (target != 0) {
            out["target"] = target;
        }
        bin.append(bytes);
        return add("bufferViews", std::move(out));
    }

    template <typename T>
    int accessor(const std::vector<T>& values, std::size_t per, int component, std::string type,
                 int target, bool normalized = false) {
        std::string bytes;
        append(bytes, values);
        json::Value out = json::Object{};
        out["bufferView"] = view(bytes, target);
        out["componentType"] = component;
        out["count"] = static_cast<std::int64_t>(values.size() / per);
        out["type"] = std::move(type);
        if (normalized) {
            out["normalized"] = true;
        }
        return add("accessors", std::move(out));
    }

    Result<int> embedded(const ModelImage& in) {
        std::string bytes;
        std::string mime = "image/png";
        if (in.path.empty()) {
            auto png = render::encode_png(in.image);
            if (!png) {
                return png.error();
            }
            bytes = std::move(png).value();
        } else {
            auto file = (*read)(in.path);
            if (!file) {
                return file.error();
            }
            std::string lower = in.path;
            std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (lower.ends_with(".jpg") || lower.ends_with(".jpeg")) {
                mime = "image/jpeg";
                bytes = std::move(file).value();
            } else if (lower.ends_with(".png")) {
                bytes = std::move(file).value();
            } else {
                auto decoded = render::decode_image(file.value());
                if (!decoded) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "\"" + in.path + "\": " + decoded.error().message);
                }
                if (decoded.value().pixels.empty() && !decoded.value().blocks.empty()) {
                    auto pixels = render::decode_image_pixels(decoded.value());
                    if (!pixels) {
                        return make_error(ErrorCode::InvalidArgument,
                                          "\"" + in.path + "\": " + pixels.error().message);
                    }
                    decoded.value().pixels = std::move(pixels).value();
                    decoded.value().blocks.clear();
                    decoded.value().block_format = render::TextureFormat::Rgba8;
                    decoded.value().mip_levels = 1;
                    decoded.value().mip_pixels.clear();
                }
                auto png = render::encode_png(decoded.value());
                if (!png) {
                    return png.error();
                }
                bytes = std::move(png).value();
            }
        }
        json::Value out = json::Object{};
        out["bufferView"] = view(bytes, 0);
        out["mimeType"] = mime;
        const int index = add("images", std::move(out));
        if (!in.path.empty()) {
            image_paths.emplace(in.path, index);
        }
        return index;
    }

    Result<int> image(const ModelImage& in) {
        if (read != nullptr) {
            if (const auto it = image_paths.find(in.path);
                !in.path.empty() && it != image_paths.end()) {
                return it->second;
            }
            return embedded(in);
        }
        if (!in.path.empty()) {
            if (const auto it = image_paths.find(in.path); it != image_paths.end()) {
                return it->second;
            }
            json::Value out = json::Object{};
            out["uri"] = relative_uri(folder, in.path);
            const int index = add("images", std::move(out));
            image_paths.emplace(in.path, index);
            return index;
        }
        auto png = render::encode_png(in.image);
        if (!png) {
            return png.error();
        }
        json::Value out = json::Object{};
        out["uri"] = "data:image/png;base64," + base64_encode(png.value());
        return add("images", std::move(out));
    }

    int sampler(const world::Surface3D& standard) {
        const std::string& filter = standard.filter;
        const bool nearest = filter.starts_with("nearest");
        const int mag = nearest ? 9728 : 9729;
        int min = mag;
        if (filter == "nearest_with_mipmaps") {
            min = 9984;
        } else if (filter == "linear_with_mipmaps") {
            min = 9987;
        }
        const int wrap = standard.repeat ? 10497 : 33071;
        const auto key = std::tuple{mag, min, wrap, wrap};
        if (const auto it = samplers.find(key); it != samplers.end()) {
            return it->second;
        }
        json::Value out = json::Object{};
        out["magFilter"] = mag;
        out["minFilter"] = min;
        out["wrapS"] = wrap;
        out["wrapT"] = wrap;
        const int index = add("samplers", std::move(out));
        samplers.emplace(key, index);
        return index;
    }

    Result<std::optional<int>> texture(int model_image, const std::string& path,
                                       const world::Surface3D& standard) {
        Result<int> source = -1;
        if (const auto it = model_images.find(model_image); it != model_images.end()) {
            source = it->second;
        } else if (model_image >= 0 &&
                   static_cast<std::size_t>(model_image) < model.images.size()) {
            source = image(model.images[static_cast<std::size_t>(model_image)]);
            if (source) {
                model_images.emplace(model_image, source.value());
            }
        } else if (!path.empty()) {
            source = image(ModelImage{.path = path, .image = {}});
        } else {
            return std::optional<int>();
        }
        if (!source) {
            return source.error();
        }
        const int with = sampler(standard);
        const auto key = std::pair{source.value(), with};
        if (const auto it = textures.find(key); it != textures.end()) {
            return std::optional<int>(it->second);
        }
        json::Value out = json::Object{};
        out["source"] = source.value();
        out["sampler"] = with;
        const int index = add("textures", std::move(out));
        textures.emplace(key, index);
        return std::optional<int>(index);
    }

    Result<json::Value> material(const ModelMaterial& in) {
        const world::Surface3D& standard = in.standard;
        json::Value out = json::Object{};
        out["name"] = in.name;
        json::Value pbr = json::Object{};
        pbr["baseColorFactor"] = linear_color(standard.albedo_color, true);
        pbr["metallicFactor"] = standard.metallic;
        pbr["roughnessFactor"] = standard.roughness;
        auto albedo = texture(in.albedo_image, standard.albedo_texture, standard);
        if (!albedo) {
            return albedo.error();
        }
        if (const std::optional<int> index = albedo.value()) {
            json::Value view = json::Object{};
            view["index"] = *index;
            const Vec3& scale = standard.uv_scale;
            const Vec3& offset = standard.uv_offset;
            if (scale.x != 1.0F || scale.y != 1.0F || offset.x != 0.0F || offset.y != 0.0F) {
                json::Value transform = json::Object{};
                transform["offset"] = json::Array{offset.x, offset.y};
                transform["scale"] = json::Array{scale.x, scale.y};
                view["extensions"]["KHR_texture_transform"] = std::move(transform);
                uses("KHR_texture_transform");
            }
            pbr["baseColorTexture"] = std::move(view);
        }
        const bool shared =
            standard.metallic_texture_channel == "blue" &&
            standard.roughness_texture_channel == "green" &&
            (in.metallic_image >= 0 ? in.metallic_image == in.roughness_image
                                    : in.roughness_image < 0 &&
                                          standard.metallic_texture == standard.roughness_texture);
        if (shared) {
            auto both = texture(in.metallic_image, standard.metallic_texture, standard);
            if (!both) {
                return both.error();
            }
            if (const std::optional<int> index = both.value()) {
                pbr["metallicRoughnessTexture"]["index"] = *index;
            }
        }
        out["pbrMetallicRoughness"] = std::move(pbr);
        if (standard.normal_enabled) {
            auto normal = texture(in.normal_image, standard.normal_texture, standard);
            if (!normal) {
                return normal.error();
            }
            if (const std::optional<int> index = normal.value()) {
                out["normalTexture"]["index"] = *index;
                if (standard.normal_scale != 1.0F) {
                    out["normalTexture"]["scale"] = standard.normal_scale;
                }
            }
        }
        if (standard.emission_enabled) {
            auto emission = texture(in.emission_image, standard.emission_texture, standard);
            if (!emission) {
                return emission.error();
            }
            if (const std::optional<int> index = emission.value()) {
                out["emissiveTexture"]["index"] = *index;
                out["emissiveFactor"] = json::Array{1.0, 1.0, 1.0};
            } else {
                out["emissiveFactor"] = linear_color(standard.emission, false);
            }
            if (standard.emission_energy_multiplier != 1.0F) {
                out["extensions"]["KHR_materials_emissive_strength"]["emissiveStrength"] =
                    standard.emission_energy_multiplier;
                uses("KHR_materials_emissive_strength");
            }
        }
        if (standard.shading == "unshaded") {
            out["extensions"]["KHR_materials_unlit"] = json::Object{};
            uses("KHR_materials_unlit");
        }
        if (standard.cull_mode == "disabled") {
            out["doubleSided"] = true;
        }
        if (standard.transparency == "alpha") {
            out["alphaMode"] = "BLEND";
        } else if (standard.transparency == "alpha_scissor") {
            out["alphaMode"] = "MASK";
            out["alphaCutoff"] = standard.alpha_scissor_threshold;
        }
        const bool has_skin_extras = in.scatter_image >= 0 || in.cavity_image >= 0 ||
                                     !standard.scatter_texture.empty() ||
                                     !standard.cavity_texture.empty() || standard.look == "skin" ||
                                     standard.subsurface_enabled;
        if (has_skin_extras) {
            json::Value skin = json::Object{};
            if (standard.look == "skin") {
                skin["look"] = standard.look;
                skin["scatter_distance_mm"] = standard.scatter_distance_mm;
                skin["skin_roughness_2"] = standard.skin_roughness_2;
                skin["skin_lobe_mix"] = standard.skin_lobe_mix;
            }
            if (standard.subsurface_enabled) {
                skin["subsurface_enabled"] = standard.subsurface_enabled;
                skin["subsurface_strength"] = standard.subsurface_strength;
                skin["subsurface_skin_mode"] = standard.subsurface_skin_mode;
                skin["subsurface_transmittance_enabled"] =
                    standard.subsurface_transmittance_enabled;
            }
            if (in.scatter_image >= 0 || !standard.scatter_texture.empty()) {
                auto scatter = texture(in.scatter_image, standard.scatter_texture, standard);
                if (!scatter) {
                    return scatter.error();
                }
                if (const std::optional<int> index = scatter.value()) {
                    skin["scatterTexture"] = *index;
                }
            }
            if (in.cavity_image >= 0 || !standard.cavity_texture.empty()) {
                auto cavity = texture(in.cavity_image, standard.cavity_texture, standard);
                if (!cavity) {
                    return cavity.error();
                }
                if (const std::optional<int> index = cavity.value()) {
                    skin["cavityTexture"] = *index;
                }
            }
            out["extras"]["slash_skin"] = std::move(skin);
        }
        return out;
    }

    int collision_mesh(const ModelCollision& collision, const world::Affine3D& where) {
        std::vector<float> positions;
        positions.reserve(collision.points.size() * 3);
        std::array<float, 3> low{};
        std::array<float, 3> high{};
        for (std::size_t i = 0; i < collision.points.size(); ++i) {
            const Vec3 p = where.apply(collision.points[i]);
            const std::array<float, 3> v{static_cast<float>(p.x), static_cast<float>(p.y),
                                         static_cast<float>(p.z)};
            positions.insert(positions.end(), v.begin(), v.end());
            for (std::size_t k = 0; k < 3; ++k) {
                low.at(k) = i == 0 ? v.at(k) : std::min(low.at(k), v.at(k));
                high.at(k) = i == 0 ? v.at(k) : std::max(high.at(k), v.at(k));
            }
        }
        json::Value attributes = json::Object{};
        const int position = accessor(positions, 3, kFloat, "VEC3", kArrayBuffer);
        document["accessors"].as_array()[static_cast<std::size_t>(position)]["min"] =
            json::Array{low[0], low[1], low[2]};
        document["accessors"].as_array()[static_cast<std::size_t>(position)]["max"] =
            json::Array{high[0], high[1], high[2]};
        attributes["POSITION"] = position;
        std::vector<std::uint32_t> indices = collision.indices;
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            std::swap(indices[i + 1], indices[i + 2]);
        }
        json::Value primitive = json::Object{};
        primitive["attributes"] = std::move(attributes);
        primitive["indices"] = accessor(indices, 1, kUnsignedInt, "SCALAR", kElementArrayBuffer);
        json::Value mesh = json::Object{};
        mesh["name"] = collision.node;
        mesh["primitives"] = json::Array{std::move(primitive)};
        return add("meshes", std::move(mesh));
    }

    void skins_and_animations() {
        for (const ModelSkin& in : model.skins) {
            json::Value skin = json::Object{};
            if (!in.name.empty()) {
                skin["name"] = in.name;
            }
            json::Array joints;
            std::vector<float> matrices;
            for (std::size_t j = 0; j < in.joints.size(); ++j) {
                joints.emplace_back(static_cast<std::int64_t>(in.joints[j]));
                const std::array<float, 16> m = j < in.inverse_binds.size()
                                                    ? in.inverse_binds[j].matrix()
                                                    : world::Affine3D{}.matrix();
                matrices.insert(matrices.end(), m.begin(), m.end());
            }
            skin["joints"] = std::move(joints);
            if (!matrices.empty()) {
                skin["inverseBindMatrices"] = accessor(matrices, 16, kFloat, "MAT4", 0);
            }
            add("skins", std::move(skin));
        }
        for (const ModelAnimation& in : model.animations) {
            json::Array channels;
            json::Array keyframes;
            for (const NodeTrack& track : in.tracks) {
                const std::size_t keys = std::min(track.times.size(), track.values.size());
                if (track.node >= model.nodes.size() || keys == 0) {
                    continue;
                }
                const std::vector<float> times(
                    track.times.begin(), track.times.begin() + static_cast<std::ptrdiff_t>(keys));
                const bool rotation = track.property == NodeProperty::Rotation;
                std::vector<float> values;
                for (std::size_t k = 0; k < keys; ++k) {
                    const std::array<float, 4>& v = track.values[k];
                    values.insert(values.end(), v.begin(), v.begin() + (rotation ? 4 : 3));
                }
                json::Value sampler = json::Object{};
                const int input = accessor(times, 1, kFloat, "SCALAR", 0);
                json::Value& input_accessor =
                    document["accessors"].as_array()[static_cast<std::size_t>(input)];
                input_accessor["min"] = json::Array{*std::ranges::min_element(times)};
                input_accessor["max"] = json::Array{*std::ranges::max_element(times)};
                sampler["input"] = input;
                sampler["output"] =
                    accessor(values, rotation ? 4 : 3, kFloat, rotation ? "VEC4" : "VEC3", 0);
                sampler["interpolation"] = track.step ? "STEP" : "LINEAR";
                json::Value target = json::Object{};
                target["node"] = static_cast<std::int64_t>(track.node);
                target["path"] = path_of(track.property);
                json::Value channel = json::Object{};
                channel["sampler"] = static_cast<std::int64_t>(keyframes.size());
                channel["target"] = std::move(target);
                keyframes.push_back(std::move(sampler));
                channels.push_back(std::move(channel));
            }
            blend_channels(in, channels, keyframes);
            if (channels.empty()) {
                continue;
            }
            json::Value animation = json::Object{};
            animation["name"] = in.loop && !loops_by_name(in.name) ? in.name + "-loop" : in.name;
            animation["channels"] = std::move(channels);
            animation["samplers"] = std::move(keyframes);
            add("animations", std::move(animation));
        }
    }

    void blend_channels(const ModelAnimation& in, json::Array& channels, json::Array& keyframes) {
        std::map<std::size_t, std::vector<const BlendShapeTrack*>> by_node;
        for (const BlendShapeTrack& track : in.blend_tracks) {
            if (track.node < model.nodes.size() && !track.times.empty()) {
                by_node[track.node].push_back(&track);
            }
        }
        for (const auto& [node, tracks] : by_node) {
            const auto part =
                std::ranges::find(model.parts, static_cast<int>(node), &ModelPart::node_index);
            if (part == model.parts.end() || part->mesh >= model.meshes.size()) {
                continue;
            }
            const ModelMesh& mesh = model.meshes[part->mesh];
            if (mesh.blend_shapes.empty()) {
                continue;
            }
            std::vector<float> times;
            bool step = true;
            for (const BlendShapeTrack* track : tracks) {
                times.insert(times.end(), track->times.begin(), track->times.end());
                step = step && track->step;
            }
            std::ranges::sort(times);
            times.erase(std::unique(times.begin(), times.end()), times.end());
            std::vector<float> values;
            values.reserve(times.size() * mesh.blend_shapes.size());
            for (const float time : times) {
                for (std::size_t k = 0; k < mesh.blend_shapes.size(); ++k) {
                    const auto found =
                        std::ranges::find_if(tracks, [&](const BlendShapeTrack* track) {
                            return track->shape == mesh.blend_shapes[k];
                        });
                    float value = k < mesh.blend_weights.size() ? mesh.blend_weights[k] : 0.0F;
                    if (found != tracks.end()) {
                        value = sample_blend_track(**found, time, in.length, false);
                    }
                    values.push_back(value);
                }
            }
            json::Value sampler = json::Object{};
            const int input = accessor(times, 1, kFloat, "SCALAR", 0);
            json::Value& input_accessor =
                document["accessors"].as_array()[static_cast<std::size_t>(input)];
            input_accessor["min"] = json::Array{times.front()};
            input_accessor["max"] = json::Array{times.back()};
            sampler["input"] = input;
            sampler["output"] = accessor(values, 1, kFloat, "SCALAR", 0);
            sampler["interpolation"] = step ? "STEP" : "LINEAR";
            json::Value target = json::Object{};
            target["node"] = static_cast<std::int64_t>(node);
            target["path"] = "weights";
            json::Value channel = json::Object{};
            channel["sampler"] = static_cast<std::int64_t>(keyframes.size());
            channel["target"] = std::move(target);
            keyframes.push_back(std::move(sampler));
            channels.push_back(std::move(channel));
        }
    }

    int zero_accessor(std::size_t count, bool bounds) {
        json::Value out = json::Object{};
        out["componentType"] = kFloat;
        out["count"] = static_cast<std::int64_t>(count);
        out["type"] = "VEC3";
        if (bounds) {
            out["min"] = json::Array{0.0F, 0.0F, 0.0F};
            out["max"] = json::Array{0.0F, 0.0F, 0.0F};
        }
        return add("accessors", std::move(out));
    }

    json::Value targets(const ModelSurface& surface, std::size_t shapes) {
        const std::size_t count = surface.vertices.size();
        json::Value out = json::Array{};
        int zero_position = -1;
        int zero_offset = -1;
        const auto is_zero = [](const std::vector<std::array<float, 3>>& offsets) {
            return std::ranges::all_of(offsets, [](const std::array<float, 3>& o) {
                return o[0] == 0.0F && o[1] == 0.0F && o[2] == 0.0F;
            });
        };
        const auto moved_vec = [](const std::array<float, 3>& o) {
            return ((o[0] * o[0]) + (o[1] * o[1]) + (o[2] * o[2])) > 1e-14F;
        };
        const auto sparse_accessor = [&](const std::vector<std::array<float, 3>>& offsets,
                                         const std::vector<std::uint32_t>& moved, int indices_bv,
                                         int index_component, bool bounds) {
            std::vector<float> values;
            values.reserve(moved.size() * 3);
            std::array<float, 3> low{0.0F, 0.0F, 0.0F};
            std::array<float, 3> high{0.0F, 0.0F, 0.0F};
            const bool all_moved = moved.size() == count;
            for (std::size_t m = 0; m < moved.size(); ++m) {
                const std::size_t i = moved[m];
                const std::array<float, 3> v =
                    i < offsets.size() ? offsets[i] : std::array<float, 3>{0.0F, 0.0F, 0.0F};
                for (std::size_t c = 0; c < 3; ++c) {
                    values.push_back(v.at(c));
                    if (all_moved && m == 0) {
                        low.at(c) = v.at(c);
                        high.at(c) = v.at(c);
                    } else {
                        low.at(c) = std::min(low.at(c), v.at(c));
                        high.at(c) = std::max(high.at(c), v.at(c));
                    }
                }
            }
            std::string val_bytes;
            append(val_bytes, values);
            const int values_bv = view(val_bytes, 0);
            json::Value sparse = json::Object{};
            sparse["count"] = static_cast<std::int64_t>(moved.size());
            json::Value sp_indices = json::Object{};
            sp_indices["bufferView"] = indices_bv;
            sp_indices["componentType"] = index_component;
            sparse["indices"] = std::move(sp_indices);
            json::Value sp_values = json::Object{};
            sp_values["bufferView"] = values_bv;
            sparse["values"] = std::move(sp_values);
            json::Value acc = json::Object{};
            acc["componentType"] = kFloat;
            acc["count"] = static_cast<std::int64_t>(count);
            acc["type"] = "VEC3";
            if (bounds) {
                acc["min"] = json::Array{low[0], low[1], low[2]};
                acc["max"] = json::Array{high[0], high[1], high[2]};
            }
            acc["sparse"] = std::move(sparse);
            return add("accessors", std::move(acc));
        };
        for (std::size_t k = 0; k < shapes; ++k) {
            const SurfaceBlendShape empty;
            const SurfaceBlendShape& shape =
                k < surface.blend_shapes.size() ? surface.blend_shapes[k] : empty;
            std::vector<std::uint32_t> moved;
            for (std::size_t i = 0; i < count; ++i) {
                const bool p_moved = i < shape.positions.size() && moved_vec(shape.positions[i]);
                const bool n_moved = i < shape.normals.size() && moved_vec(shape.normals[i]);
                const bool t_moved = i < shape.tangents.size() && moved_vec(shape.tangents[i]);
                if (p_moved || n_moved || t_moved) {
                    moved.push_back(static_cast<std::uint32_t>(i));
                }
            }
            const bool use_sparse = !moved.empty() && (moved.size() * 2 <= count);
            int shared_indices_bv = -1;
            int shared_index_component = 5123;
            if (use_sparse) {
                std::string idx_bytes;
                if (count > 65536) {
                    shared_index_component = 5125;
                    append(idx_bytes, moved);
                } else {
                    shared_index_component = 5123;
                    std::vector<std::uint16_t> small_idx;
                    small_idx.reserve(moved.size());
                    for (const std::uint32_t idx : moved) {
                        small_idx.push_back(static_cast<std::uint16_t>(idx));
                    }
                    append(idx_bytes, small_idx);
                }
                shared_indices_bv = view(idx_bytes, 0);
            }
            const auto flat = [count](const std::vector<std::array<float, 3>>& offsets) {
                std::vector<float> values(count * 3, 0.0F);
                for (std::size_t i = 0; i < count && i < offsets.size(); ++i) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        values[(i * 3) + c] = offsets[i].at(c);
                    }
                }
                return values;
            };
            const auto offsets_accessor = [&](const std::vector<std::array<float, 3>>& offsets) {
                if (is_zero(offsets)) {
                    if (zero_offset < 0) {
                        zero_offset = zero_accessor(count, false);
                    }
                    return zero_offset;
                }
                if (use_sparse) {
                    return sparse_accessor(offsets, moved, shared_indices_bv,
                                           shared_index_component, false);
                }
                return accessor(flat(offsets), 3, kFloat, "VEC3", kArrayBuffer);
            };
            json::Value target = json::Object{};
            if (is_zero(shape.positions)) {
                if (zero_position < 0) {
                    zero_position = zero_accessor(count, true);
                }
                target["POSITION"] = zero_position;
            } else if (use_sparse) {
                target["POSITION"] = sparse_accessor(shape.positions, moved, shared_indices_bv,
                                                     shared_index_component, true);
            } else {
                const std::vector<float> positions = flat(shape.positions);
                std::array<float, 3> low{};
                std::array<float, 3> high{};
                for (std::size_t i = 0; i < count; ++i) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        const float v = positions[(i * 3) + c];
                        low.at(c) = i == 0 ? v : std::min(low.at(c), v);
                        high.at(c) = i == 0 ? v : std::max(high.at(c), v);
                    }
                }
                const int position = accessor(positions, 3, kFloat, "VEC3", kArrayBuffer);
                document["accessors"].as_array()[static_cast<std::size_t>(position)]["min"] =
                    json::Array{low[0], low[1], low[2]};
                document["accessors"].as_array()[static_cast<std::size_t>(position)]["max"] =
                    json::Array{high[0], high[1], high[2]};
                target["POSITION"] = position;
            }
            if (!shape.normals.empty()) {
                target["NORMAL"] = offsets_accessor(shape.normals);
            }
            if (!shape.tangents.empty()) {
                target["TANGENT"] = offsets_accessor(shape.tangents);
            }
            out.push_back(std::move(target));
        }
        return out;
    }

    json::Value primitive(const ModelSurface& surface, std::size_t shapes = 0) {
        const std::size_t count = surface.vertices.size();
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<float> tangents;
        std::vector<float> uvs;
        std::vector<std::uint8_t> colors;
        positions.reserve(count * 3);
        std::array<float, 3> low{};
        std::array<float, 3> high{};
        for (std::size_t i = 0; i < count; ++i) {
            const render::Vertex3D& v = surface.vertices[i];
            positions.insert(positions.end(), v.position.begin(), v.position.end());
            normals.insert(normals.end(), v.normal.begin(), v.normal.end());
            tangents.insert(tangents.end(), v.tangent.begin(), v.tangent.end());
            uvs.insert(uvs.end(), v.uv.begin(), v.uv.end());
            colors.insert(colors.end(), v.rgba.begin(), v.rgba.end());
            for (std::size_t k = 0; k < 3; ++k) {
                low.at(k) = i == 0 ? v.position.at(k) : std::min(low.at(k), v.position.at(k));
                high.at(k) = i == 0 ? v.position.at(k) : std::max(high.at(k), v.position.at(k));
            }
        }
        json::Value attributes = json::Object{};
        const int position = accessor(positions, 3, kFloat, "VEC3", kArrayBuffer);
        document["accessors"].as_array()[static_cast<std::size_t>(position)]["min"] =
            json::Array{low[0], low[1], low[2]};
        document["accessors"].as_array()[static_cast<std::size_t>(position)]["max"] =
            json::Array{high[0], high[1], high[2]};
        attributes["POSITION"] = position;
        attributes["NORMAL"] = accessor(normals, 3, kFloat, "VEC3", kArrayBuffer);
        attributes["TANGENT"] = accessor(tangents, 4, kFloat, "VEC4", kArrayBuffer);
        attributes["TEXCOORD_0"] = accessor(uvs, 2, kFloat, "VEC2", kArrayBuffer);
        const bool colored = surface.material >= 0 &&
                             static_cast<std::size_t>(surface.material) < model.materials.size() &&
                             model.materials[static_cast<std::size_t>(surface.material)]
                                 .standard.vertex_color_use_as_albedo;
        if (colored) {
            attributes["COLOR_0"] = accessor(colors, 4, kUnsignedByte, "VEC4", kArrayBuffer, true);
        }
        if (count > 0 && surface.weights.size() == count) {
            const bool eight = std::ranges::any_of(surface.weights, [](const VertexWeights& w) {
                return w.weights[4] != 0.0F || w.weights[5] != 0.0F || w.weights[6] != 0.0F ||
                       w.weights[7] != 0.0F;
            });
            for (std::size_t set = 0; set < (eight ? 2U : 1U); ++set) {
                std::vector<std::uint16_t> joints;
                std::vector<float> weights;
                for (const VertexWeights& w : surface.weights) {
                    for (std::size_t k = set * 4; k < (set * 4) + 4; ++k) {
                        joints.push_back(w.joints.at(k));
                        weights.push_back(w.weights.at(k));
                    }
                }
                attributes["JOINTS_" + std::to_string(set)] =
                    accessor(joints, 4, kUnsignedShort, "VEC4", kArrayBuffer);
                attributes["WEIGHTS_" + std::to_string(set)] =
                    accessor(weights, 4, kFloat, "VEC4", kArrayBuffer);
            }
        }
        std::vector<std::uint32_t> indices = surface.indices;
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            std::swap(indices[i + 1], indices[i + 2]);
        }
        json::Value out = json::Object{};
        out["attributes"] = std::move(attributes);
        if (count <= 0xFFFFU) {
            const std::vector<std::uint16_t> small(indices.begin(), indices.end());
            out["indices"] = accessor(small, 1, kUnsignedShort, "SCALAR", kElementArrayBuffer);
        } else {
            out["indices"] = accessor(indices, 1, kUnsignedInt, "SCALAR", kElementArrayBuffer);
        }
        if (surface.material >= 0 &&
            static_cast<std::size_t>(surface.material) < model.materials.size()) {
            out["material"] = surface.material;
        }
        if (shapes > 0 && count > 0) {
            out["targets"] = targets(surface, shapes);
        }
        return out;
    }
};

std::string hint_of(const ModelCollision& collision, bool drawn) {
    if (drawn) {
        return collision.convex ? "-convcol" : "-col";
    }
    return collision.convex ? "-convcolonly" : "-colonly";
}

Result<std::pair<json::Value, std::string>> document_of(const Model& model, std::string_view path,
                                                        const ModelReader* read) {
    const std::size_t slash = path.rfind('/');
    Writer writer{.model = model,
                  .folder =
                      slash == std::string_view::npos ? "" : std::string(path.substr(0, slash)),
                  .document = json::Object{},
                  .bin = {},
                  .image_paths = {},
                  .model_images = {},
                  .samplers = {},
                  .textures = {},
                  .extensions = {},
                  .read = read};
    writer.document["asset"]["version"] = "2.0";
    writer.document["asset"]["generator"] = "SlashEngine";
    for (const ModelMaterial& in : model.materials) {
        auto material = writer.material(in);
        if (!material) {
            return material.error();
        }
        writer.add("materials", std::move(material).value());
    }
    std::vector<int> meshes(model.meshes.size(), -1);
    for (std::size_t i = 0; i < model.meshes.size(); ++i) {
        json::Value primitives = json::Array{};
        const ModelMesh& in = model.meshes[i];
        for (const ModelSurface& surface : in.surfaces) {
            if (!surface.vertices.empty() && surface.indices.size() >= 3) {
                primitives.push_back(writer.primitive(surface, in.blend_shapes.size()));
            }
        }
        if (primitives.size() == 0) {
            continue;
        }
        json::Value mesh = json::Object{};
        if (!in.name.empty()) {
            mesh["name"] = in.name;
        }
        mesh["primitives"] = std::move(primitives);
        if (!in.blend_shapes.empty()) {
            json::Array weights;
            json::Array names;
            for (std::size_t k = 0; k < in.blend_shapes.size(); ++k) {
                weights.emplace_back(k < in.blend_weights.size() ? in.blend_weights[k] : 0.0F);
                names.emplace_back(in.blend_shapes[k]);
            }
            mesh["weights"] = std::move(weights);
            mesh["extras"]["targetNames"] = std::move(names);
        }
        meshes[i] = writer.add("meshes", std::move(mesh));
    }
    const auto mesh_of = [&](const ModelPart& part) {
        return part.mesh < meshes.size() ? meshes[part.mesh] : -1;
    };
    json::Array roots;
    std::vector<const ModelCollision*> loose;
    if (!model.nodes.empty()) {
        std::vector<json::Value> nodes(model.nodes.size(), json::Value(json::Object{}));
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            const ModelNode& in = model.nodes[i];
            json::Value& out = nodes[i];
            out["name"] = in.name;
            if (in.position != Vec3{}) {
                out["translation"] = numbers(in.position);
            }
            if (in.rotation != Quat{}) {
                out["rotation"] =
                    json::Array{in.rotation.x, in.rotation.y, in.rotation.z, in.rotation.w};
            }
            if (in.scale != Vec3{1.0F, 1.0F, 1.0F}) {
                out["scale"] = numbers(in.scale);
            }
        }
        std::vector<std::vector<int>> children(model.nodes.size());
        std::vector<json::Value> extra;
        for (const ModelPart& part : model.parts) {
            const int mesh = mesh_of(part);
            if (mesh < 0 || part.node_index < 0 ||
                static_cast<std::size_t>(part.node_index) >= nodes.size()) {
                continue;
            }
            json::Value& node = nodes[static_cast<std::size_t>(part.node_index)];
            const bool skinned = part.skin >= 0 &&
                                 static_cast<std::size_t>(part.skin) < model.skins.size() &&
                                 weighted(model.meshes[part.mesh]);
            if (node.find("mesh") == nullptr) {
                node["mesh"] = mesh;
                if (skinned) {
                    node["skin"] = part.skin;
                }
                continue;
            }
            json::Value more = json::Object{};
            more["name"] = part.node + "_" + std::to_string(extra.size() + 2);
            more["mesh"] = mesh;
            if (skinned) {
                more["skin"] = part.skin;
            }
            children[static_cast<std::size_t>(part.node_index)].push_back(
                static_cast<int>(model.nodes.size() + extra.size()));
            extra.push_back(std::move(more));
        }
        std::vector<world::Affine3D> globals;
        std::vector<bool> hinted(model.nodes.size(), false);
        for (const ModelCollision& collision : model.collision) {
            if (collision.node_index < 0 ||
                static_cast<std::size_t>(collision.node_index) >= nodes.size() ||
                hinted[static_cast<std::size_t>(collision.node_index)]) {
                loose.push_back(&collision);
                continue;
            }
            const auto at = static_cast<std::size_t>(collision.node_index);
            hinted[at] = true;
            json::Value& node = nodes[at];
            const bool drawn = node.find("mesh") != nullptr;
            node["name"] = model.nodes[at].name + hint_of(collision, drawn);
            if (!drawn) {
                if (globals.empty()) {
                    globals = node_globals(model, rest_pose(model));
                }
                node["mesh"] = writer.collision_mesh(collision, globals[at].inverse());
            }
        }
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            const int parent = model.nodes[i].parent;
            if (parent >= 0 && static_cast<std::size_t>(parent) < model.nodes.size()) {
                children[static_cast<std::size_t>(parent)].push_back(static_cast<int>(i));
            } else {
                roots.emplace_back(static_cast<std::int64_t>(i));
            }
        }
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            std::ranges::sort(children[i]);
            if (!children[i].empty()) {
                json::Array list;
                for (const int child : children[i]) {
                    list.emplace_back(child);
                }
                nodes[i]["children"] = std::move(list);
            }
            writer.add("nodes", std::move(nodes[i]));
        }
        for (json::Value& more : extra) {
            writer.add("nodes", std::move(more));
        }
        writer.skins_and_animations();
    } else {
        std::vector<bool> placed(model.collision.size(), false);
        for (const ModelPart& part : model.parts) {
            const int mesh = mesh_of(part);
            if (mesh < 0) {
                continue;
            }
            json::Value node = json::Object{};
            node["name"] = part.node;
            for (std::size_t i = 0; i < model.collision.size(); ++i) {
                if (!placed[i] && model.collision[i].node == part.node) {
                    placed[i] = true;
                    node["name"] = part.node + hint_of(model.collision[i], true);
                    break;
                }
            }
            node["mesh"] = mesh;
            const NodePose pose = decompose(part.transform);
            if (pose.position != Vec3{}) {
                node["translation"] = numbers(pose.position);
            }
            if (pose.rotation != Quat{}) {
                node["rotation"] =
                    json::Array{pose.rotation.x, pose.rotation.y, pose.rotation.z, pose.rotation.w};
            }
            if (pose.scale != Vec3{1.0F, 1.0F, 1.0F}) {
                node["scale"] = numbers(pose.scale);
            }
            roots.emplace_back(writer.add("nodes", std::move(node)));
        }
        for (std::size_t i = 0; i < model.collision.size(); ++i) {
            if (!placed[i]) {
                loose.push_back(&model.collision[i]);
            }
        }
    }
    for (const ModelCollision* collision : loose) {
        json::Value node = json::Object{};
        node["name"] = collision->node + hint_of(*collision, false);
        node["mesh"] = writer.collision_mesh(*collision, {});
        roots.emplace_back(writer.add("nodes", std::move(node)));
    }
    json::Value scene = json::Object{};
    scene["nodes"] = std::move(roots);
    writer.add("scenes", std::move(scene));
    writer.document["scene"] = 0;
    if (!writer.extensions.empty()) {
        json::Array used;
        for (const std::string& name : writer.extensions) {
            used.emplace_back(name);
        }
        writer.document["extensionsUsed"] = std::move(used);
    }
    if (!writer.bin.empty()) {
        json::Value buffer = json::Object{};
        buffer["byteLength"] = static_cast<std::int64_t>(writer.bin.size());
        if (read == nullptr) {
            buffer["uri"] = "data:application/octet-stream;base64," + base64_encode(writer.bin);
        }
        writer.add("buffers", std::move(buffer));
    }
    return std::pair(std::move(writer.document), std::move(writer.bin));
}

void append_u32(std::string& out, std::uint32_t value) {
    for (std::uint32_t shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFU));
    }
}

}

Result<std::string> write_gltf(const Model& model, std::string_view path) {
    auto made = document_of(model, path, nullptr);
    if (!made) {
        return made.error();
    }
    return json::write(made.value().first, json::Style::Pretty) + "\n";
}

Result<std::string> write_glb(const Model& model, std::string_view path, const ModelReader& read) {
    auto made = document_of(model, path, &read);
    if (!made) {
        return made.error();
    }
    std::string text = json::write(made.value().first, json::Style::Compact);
    while (text.size() % 4 != 0) {
        text.push_back(' ');
    }
    std::string& bin = made.value().second;
    while (bin.size() % 4 != 0) {
        bin.push_back('\0');
    }
    const std::size_t length = 12 + 8 + text.size() + (bin.empty() ? 0 : 8 + bin.size());
    std::string out;
    out.reserve(length);
    out += "glTF";
    append_u32(out, 2);
    append_u32(out, static_cast<std::uint32_t>(length));
    append_u32(out, static_cast<std::uint32_t>(text.size()));
    out += "JSON";
    out += text;
    if (!bin.empty()) {
        append_u32(out, static_cast<std::uint32_t>(bin.size()));
        out += std::string_view("BIN\0", 4);
        out += bin;
    }
    return out;
}

}
