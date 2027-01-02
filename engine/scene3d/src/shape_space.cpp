#include "slash/scene3d/shape_space.hpp"

#include "slash/core/json.hpp"
#include "slash/core/linear.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/shapes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

std::string format_mode_name(std::size_t index) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "mode_%02zu", index);
    return buf;
}

std::string resolve_relative_glb(std::string_view json_path, std::string_view glb_rel) {
    namespace fs = std::filesystem;
    const fs::path gp(glb_rel);
    if (gp.is_absolute()) {
        return gp.lexically_normal().generic_string();
    }
    const fs::path parent = fs::path(json_path).parent_path();
    if (parent.empty()) {
        return gp.lexically_normal().generic_string();
    }
    return (parent / gp).lexically_normal().generic_string();
}

}

Result<ShapeSpace> learn_shape_space(const FaceBase& base,
                                     std::span<const std::vector<Vec3>> fitted,
                                     double keep_variance, int max_modes) {
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no head mesh");
    }
    if (fitted.size() < 3U) {
        return make_error(ErrorCode::InvalidArgument,
                          "at least 3 fitted faces are required to learn a shape space");
    }
    if (!(keep_variance > 0.0) || keep_variance > 1.0 || !std::isfinite(keep_variance)) {
        return make_error(ErrorCode::InvalidArgument, "keep_variance must be in (0, 1]");
    }
    if (max_modes < 1) {
        return make_error(ErrorCode::InvalidArgument, "max_modes must be at least 1");
    }

    const std::size_t vcount = base.vertex_count();
    const std::size_t skin_count = base.rest.meshes[0].surfaces[0].vertices.size();
    const std::size_t k_count = fitted.size();

    std::vector<Vec3> rest_all;
    rest_all.reserve(vcount);
    for (const ModelSurface& surf : base.rest.meshes[0].surfaces) {
        for (const render::Vertex3D& v : surf.vertices) {
            rest_all.push_back({static_cast<real_t>(v.position[0]),
                                static_cast<real_t>(v.position[1]),
                                static_cast<real_t>(v.position[2])});
        }
    }

    std::vector<std::vector<double>> centered(k_count, std::vector<double>(vcount * 3U, 0.0));
    for (std::size_t k = 0; k < k_count; ++k) {
        if (fitted[k].size() != vcount && fitted[k].size() != skin_count) {
            return make_error(ErrorCode::InvalidArgument,
                              "fitted face " + std::to_string(k) + " has " +
                                  std::to_string(fitted[k].size()) + " vertices, expected " +
                                  std::to_string(vcount) + " or " + std::to_string(skin_count));
        }
    }

    std::vector<double> col(k_count, 0.0);
    const auto inv_k = 1.0 / static_cast<double>(k_count);
    for (std::size_t v = 0; v < vcount; ++v) {
        for (int axis = 0; axis < 3; ++axis) {
            for (std::size_t k = 0; k < k_count; ++k) {
                const Vec3 p = v < fitted[k].size() ? fitted[k][v] : rest_all[v];
                auto val = static_cast<double>(p.z);
                if (axis == 0) {
                    val = static_cast<double>(p.x);
                } else if (axis == 1) {
                    val = static_cast<double>(p.y);
                }
                col[k] = val;
            }
            const double mean = ordered_sum(col) * inv_k;
            const std::size_t idx = (v * 3U) + static_cast<std::size_t>(axis);
            for (std::size_t k = 0; k < k_count; ++k) {
                centered[k][idx] = col[k] - mean;
            }
        }
    }

    DenseMatrix gram;
    gram.rows = static_cast<int>(k_count);
    gram.cols = static_cast<int>(k_count);
    gram.values.assign(k_count * k_count, 0.0);
    for (std::size_t a = 0; a < k_count; ++a) {
        for (std::size_t b = a; b < k_count; ++b) {
            const double dot = ordered_dot(centered[a], centered[b]);
            gram.at(static_cast<int>(a), static_cast<int>(b)) = dot;
            gram.at(static_cast<int>(b), static_cast<int>(a)) = dot;
        }
    }

    const SymmetricEigen eig = symmetric_eigen(std::move(gram), 64);
    std::vector<std::size_t> order(k_count);
    for (std::size_t i = 0; i < k_count; ++i) {
        order[i] = i;
    }
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (eig.values[a] != eig.values[b]) {
            return eig.values[a] > eig.values[b];
        }
        return a < b;
    });

    std::vector<double> pos_eigs;
    pos_eigs.reserve(k_count);
    for (const std::size_t idx : order) {
        if (eig.values[idx] > 0.0) {
            pos_eigs.push_back(eig.values[idx]);
        }
    }
    const double total_var = ordered_sum(pos_eigs);
    if (total_var <= 1e-18) {
        return make_error(ErrorCode::InvalidArgument, "fitted faces have zero shape variance");
    }

    ShapeSpace out;
    out.base_key = base.key;

    const std::size_t max_keep = std::min<std::size_t>(static_cast<std::size_t>(max_modes),
                                                       k_count > 1U ? k_count - 1U : 1U);
    double cum_var = 0.0;
    std::vector<double> accum(k_count, 0.0);

    for (std::size_t r = 0; r < max_keep; ++r) {
        const std::size_t eig_col = order[r];
        const double lam = eig.values[eig_col];
        if (lam <= total_var * 1e-12) {
            break;
        }
        const double inv_sqrt_lam = 1.0 / std::sqrt(lam);
        std::vector<double> dir(vcount * 3U, 0.0);
        for (std::size_t d = 0; d < vcount * 3U; ++d) {
            for (std::size_t k = 0; k < k_count; ++k) {
                accum[k] =
                    eig.vectors.at(static_cast<int>(k), static_cast<int>(eig_col)) * centered[k][d];
            }
            dir[d] = ordered_sum(accum) * inv_sqrt_lam;
        }

        const double norm = std::sqrt(ordered_dot(dir, dir));
        if (norm <= 1e-12) {
            break;
        }
        const double inv_norm = 1.0 / norm;
        for (double& c : dir) {
            c *= inv_norm;
        }
        double sign = 1.0;
        for (const double c : dir) {
            if (std::abs(c) > 1e-9) {
                sign = c < 0.0 ? -1.0 : 1.0;
                break;
            }
        }
        if (sign < 0.0) {
            for (double& c : dir) {
                c = -c;
            }
        }

        const double sigma_m = std::sqrt(lam / static_cast<double>(k_count - 1U));
        const double sigma_mm = sigma_m * 1000.0;

        FaceMode mode;
        mode.name = format_mode_name(out.modes.size());
        mode.sigma = static_cast<float>(sigma_mm * 0.001);
        for (std::size_t v = 0; v < vcount; ++v) {
            const auto fx = static_cast<float>(dir[(v * 3U) + 0U]);
            const auto fy = static_cast<float>(dir[(v * 3U) + 1U]);
            const auto fz = static_cast<float>(dir[(v * 3U) + 2U]);
            if (fx != 0.0F || fy != 0.0F || fz != 0.0F) {
                mode.vertices.push_back(static_cast<std::uint32_t>(v));
                mode.offsets.push_back(
                    {static_cast<real_t>(fx), static_cast<real_t>(fy), static_cast<real_t>(fz)});
            }
        }
        out.modes.push_back(std::move(mode));
        const double share = lam / total_var;
        out.variance.push_back(share);
        cum_var += share;
        if (cum_var >= keep_variance) {
            break;
        }
    }

    if (out.modes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "failed to extract any principal modes");
    }
    return out;
}

Result<std::pair<std::string, std::string>> serialize_shape_space(const FaceBase& base,
                                                                  const ShapeSpace& space,
                                                                  std::string_view glb_rel_path) {
    if (base.rest.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no head mesh");
    }
    if (space.base_key.empty()) {
        return make_error(ErrorCode::InvalidArgument, "shape space has empty base key");
    }
    if (space.modes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "shape space has no modes");
    }

    const std::size_t vcount = base.vertex_count();
    Model glb_model;
    ModelMaterial mat;
    mat.name = "shapes";
    glb_model.materials.push_back(std::move(mat));

    ModelMesh mesh;
    mesh.name = "shapes";
    mesh.blend_shapes.reserve(space.modes.size());
    for (const FaceMode& m : space.modes) {
        mesh.blend_shapes.push_back(m.name);
    }

    std::size_t surf_offset = 0;
    for (const ModelSurface& src : base.rest.meshes[0].surfaces) {
        ModelSurface dst;
        dst.material = 0;
        dst.vertices = src.vertices;
        dst.indices = src.indices;
        dst.blend_shapes.resize(space.modes.size());
        for (std::size_t mi = 0; mi < space.modes.size(); ++mi) {
            dst.blend_shapes[mi].positions.assign(src.vertices.size(), {0.0F, 0.0F, 0.0F});
            const FaceMode& fm = space.modes[mi];
            const std::size_t n = std::min(fm.vertices.size(), fm.offsets.size());
            for (std::size_t k = 0; k < n; ++k) {
                const std::uint32_t v = fm.vertices[k];
                if (v >= surf_offset && v < surf_offset + src.vertices.size()) {
                    const std::size_t local = v - surf_offset;
                    dst.blend_shapes[mi].positions[local] = {to_float(fm.offsets[k].x),
                                                             to_float(fm.offsets[k].y),
                                                             to_float(fm.offsets[k].z)};
                }
            }
        }
        surf_offset += src.vertices.size();
        mesh.surfaces.push_back(std::move(dst));
    }
    if (surf_offset != vcount) {
        return make_error(ErrorCode::InvalidArgument, "face base vertex count mismatch");
    }
    glb_model.meshes.push_back(std::move(mesh));

    ModelNode node;
    node.name = "shapes";
    glb_model.nodes.push_back(std::move(node));
    ModelPart part;
    part.node = "shapes";
    part.mesh = 0;
    part.node_index = 0;
    glb_model.parts.push_back(std::move(part));

    const ModelReader no_files = [](std::string_view /*p*/) -> Result<std::string> {
        return make_error(ErrorCode::NotFound, "unused");
    };
    auto glb_bytes = write_glb(glb_model, glb_rel_path, no_files);
    if (!glb_bytes) {
        return glb_bytes.error();
    }

    json::Value doc = json::Object{};
    doc["format"] = 1;
    doc["base"] = space.base_key;
    doc["glb"] = std::string(glb_rel_path);
    json::Array modes_json;
    modes_json.reserve(space.modes.size());
    for (const FaceMode& fm : space.modes) {
        json::Value entry = json::Object{};
        entry["name"] = fm.name;
        entry["sigma_mm"] = static_cast<double>(fm.sigma) * 1000.0;
        modes_json.push_back(std::move(entry));
    }
    doc["modes"] = std::move(modes_json);
    if (space.skin && !space.skin->regions.empty()) {
        json::Value regions_obj = json::Object{};
        for (const auto& [rname, rs] : space.skin->regions) {
            json::Value ro = json::Object{};
            ro["pore_mm"] = rs.pore_mm;
            ro["pore_spacing_mm"] = rs.pore_spacing_mm;
            ro["colour_spread"] = rs.colour_spread;
            ro["colour_mean"] = json::Array{static_cast<double>(rs.colour_mean.x),
                                            static_cast<double>(rs.colour_mean.y),
                                            static_cast<double>(rs.colour_mean.z)};
            ro["gloss"] = rs.gloss;
            regions_obj[rname] = std::move(ro);
        }
        json::Value skin_obj = json::Object{};
        skin_obj["regions"] = std::move(regions_obj);
        doc["skin"] = std::move(skin_obj);
    }
    std::string json_text = json::write(doc, json::Style::Pretty) + "\n";

    return std::make_pair(std::move(json_text), std::move(glb_bytes).value());
}

Result<void> write_shape_space(const FaceBase& base, const ShapeSpace& space,
                               std::string_view json_path) {
    namespace fs = std::filesystem;
    if (!world::is_shapes_path(json_path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "shape space path must end with .shapes.json");
    }
    const std::string stem =
        std::string(json_path.substr(0, json_path.size() - world::kShapesSuffix.size()));
    const std::string glb_full = stem + ".shapes.glb";
    const std::string glb_rel = fs::path(glb_full).filename().string();

    auto serialized = serialize_shape_space(base, space, glb_rel);
    if (!serialized) {
        return serialized.error();
    }
    if (const fs::path parent = fs::path(json_path).parent_path(); !parent.empty()) {
        if (auto mk = platform::create_directories(parent.string()); !mk) {
            return mk.error();
        }
    }
    if (auto w = platform::write_file(glb_full, serialized.value().second); !w) {
        return w.error();
    }
    if (auto w = platform::write_file(std::string(json_path), serialized.value().first); !w) {
        return w.error();
    }
    return {};
}

Result<ShapeSpace> read_shape_space(std::string_view json_path, const ModelReader& read) {
    if (!read) {
        return make_error(ErrorCode::InvalidArgument, "reader is required to load shape space");
    }
    auto text = read(json_path);
    if (!text) {
        return text.error();
    }
    auto parsed = json::parse(text.value());
    if (!parsed) {
        return parsed.error();
    }
    if (const auto errors = world::validate_shapes(parsed.value()); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          errors.front().path + ": " + errors.front().message);
    }

    const json::Value& doc = parsed.value();
    const std::string& base_key = doc.find("base")->as_string();
    const std::string& glb_ref = doc.find("glb")->as_string();
    const auto& modes_arr = doc.find("modes")->as_array();

    const std::string glb_path = resolve_relative_glb(json_path, glb_ref);
    auto glb_bytes = read(glb_path);
    if (!glb_bytes && glb_path != glb_ref) {
        glb_bytes = read(glb_ref);
    }
    if (!glb_bytes) {
        return make_error(glb_bytes.error().code, "could not read shape space glb \"" + glb_ref +
                                                      "\": " + glb_bytes.error().message);
    }
    auto loaded = load_model(glb_bytes.value(), glb_ref, read);
    if (!loaded) {
        return loaded.error();
    }
    if (loaded.value().meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "shape space glb has no mesh");
    }

    const ModelMesh& mesh = loaded.value().meshes[0];
    ShapeSpace out;
    out.base_key = base_key;
    out.modes.resize(modes_arr.size());
    for (std::size_t mi = 0; mi < modes_arr.size(); ++mi) {
        out.modes[mi].name = modes_arr[mi].find("name")->as_string();
        const double sigma_mm = modes_arr[mi].find("sigma_mm")->as_double();
        out.modes[mi].sigma = static_cast<float>(sigma_mm * 0.001);
    }
    if (const json::Value* skin_val = doc.find("skin");
        skin_val != nullptr && skin_val->is_object()) {
        if (const json::Value* reg_obj = skin_val->find("regions");
            reg_obj != nullptr && reg_obj->is_object()) {
            SkinStatistics stats;
            for (const auto& [rname, rv] : reg_obj->as_object()) {
                if (!rv.is_object()) {
                    continue;
                }
                RegionSkin rs;
                if (const json::Value* v = rv.find("pore_mm"); v != nullptr) {
                    rs.pore_mm = v->as_double();
                }
                if (const json::Value* v = rv.find("pore_spacing_mm"); v != nullptr) {
                    rs.pore_spacing_mm = v->as_double();
                }
                if (const json::Value* v = rv.find("colour_spread"); v != nullptr) {
                    rs.colour_spread = v->as_double();
                }
                if (const json::Value* v = rv.find("colour_mean");
                    v != nullptr && v->is_array() && v->as_array().size() == 3U) {
                    rs.colour_mean = {static_cast<real_t>(v->as_array()[0].as_double()),
                                      static_cast<real_t>(v->as_array()[1].as_double()),
                                      static_cast<real_t>(v->as_array()[2].as_double())};
                }
                if (const json::Value* v = rv.find("gloss"); v != nullptr) {
                    rs.gloss = v->as_double();
                }
                stats.regions.emplace_back(rname, rs);
            }
            if (!stats.regions.empty()) {
                out.skin = std::move(stats);
            }
        }
    }
    if (!mesh.blend_shapes.empty()) {
        if (mesh.blend_shapes.size() != out.modes.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "shape space glb morph target name count (" +
                                  std::to_string(mesh.blend_shapes.size()) +
                                  ") does not match modes count (" +
                                  std::to_string(out.modes.size()) + ")");
        }
        for (std::size_t mi = 0; mi < out.modes.size(); ++mi) {
            if (mesh.blend_shapes[mi] != out.modes[mi].name) {
                return make_error(ErrorCode::InvalidArgument,
                                  "shape space glb morph target " + std::to_string(mi) +
                                      " name \"" + mesh.blend_shapes[mi] + "\" does not match \"" +
                                      out.modes[mi].name + "\"");
            }
        }
    }

    std::size_t surf_offset = 0;
    for (const ModelSurface& surf : mesh.surfaces) {
        if (surf.vertices.empty()) {
            continue;
        }
        if (surf.blend_shapes.size() != modes_arr.size()) {
            return make_error(
                ErrorCode::InvalidArgument,
                "shape space glb morph target count (" + std::to_string(surf.blend_shapes.size()) +
                    ") does not match modes count (" + std::to_string(modes_arr.size()) + ")");
        }
        for (std::size_t mi = 0; mi < modes_arr.size(); ++mi) {
            const auto& pos = surf.blend_shapes[mi].positions;
            if (pos.size() != surf.vertices.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "shape space morph target vertex count mismatch");
            }
            for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
                const auto& d = pos[i];
                if (d[0] != 0.0F || d[1] != 0.0F || d[2] != 0.0F) {
                    out.modes[mi].vertices.push_back(static_cast<std::uint32_t>(surf_offset + i));
                    out.modes[mi].offsets.push_back({static_cast<real_t>(d[0]),
                                                     static_cast<real_t>(d[1]),
                                                     static_cast<real_t>(d[2])});
                }
            }
        }
        surf_offset += surf.vertices.size();
    }
    return out;
}

Result<ShapeSpace> read_shape_space(std::string_view json_path) {
    const ModelReader disk_reader = [](std::string_view p) -> Result<std::string> {
        return platform::read_file(std::string(p));
    };
    return read_shape_space(json_path, disk_reader);
}

}
