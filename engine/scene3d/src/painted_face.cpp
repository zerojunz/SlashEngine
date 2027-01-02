#include "slash/scene3d/painted_face.hpp"

#include "slash/core/json.hpp"
#include "slash/core/sha256.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

std::mutex& cache_mutex() {
    static std::mutex m;
    return m;
}

PaintedSkinCacheHook& cache_hook() {
    static PaintedSkinCacheHook h;
    return h;
}

bool valid_skin_resolution(int size) {
    return size == 512 || size == 1024 || size == 2048 || size == 4096 || size == 8192;
}

double vec3_len(const std::array<double, 3>& v) {
    return std::sqrt((v[0] * v[0]) + (v[1] * v[1]) + (v[2] * v[2]));
}

}

void set_painted_skin_cache(PaintedSkinCacheHook hook) {
    const std::scoped_lock lock(cache_mutex());
    cache_hook() = std::move(hook);
}

std::string painted_skin_cache_key(const FaceBase& base, const world::CharacterFace& face, int size,
                                   const SkinStatistics* target_stats) {
    json::Value doc = json::Object{};
    doc["code"] = static_cast<std::int64_t>(kPaintedSkinVersion);
    doc["head_key"] = base.key;
    doc["size"] = static_cast<std::int64_t>(size);
    doc["melanin"] = static_cast<double>(face.tone.melanin);
    doc["eumelanin"] = static_cast<double>(face.tone.eumelanin);
    doc["blood"] = static_cast<double>(face.tone.blood);
    doc["age"] = static_cast<double>(face.age);
    doc["beard"] = face.beard;
    doc["seed"] = static_cast<std::int64_t>(face.seed);
    doc["pores"] = static_cast<double>(face.skin.pores);
    doc["wrinkles"] = static_cast<double>(face.skin.wrinkles);
    doc["blotches"] = static_cast<double>(face.skin.blotches);
    doc["oil"] = static_cast<double>(face.skin.oil);
    auto vec_arr = [](std::initializer_list<double> values) -> json::Value {
        json::Array arr;
        arr.reserve(values.size());
        for (const double val : values) {
            arr.emplace_back(val);
        }
        return {std::move(arr)};
    };
    auto kv_pair = [](const std::string& key, double val) -> json::Value {
        json::Array pair;
        pair.reserve(2U);
        pair.emplace_back(key);
        pair.emplace_back(val);
        return {std::move(pair)};
    };
    doc["lips"] = vec_arr({static_cast<double>(face.lips.x), static_cast<double>(face.lips.y),
                           static_cast<double>(face.lips.z), static_cast<double>(face.lips.w)});
    json::Array marks_arr;
    for (const world::FaceMark& mk : face.marks) {
        json::Value mo = json::Object{};
        mo["kind"] = mk.kind;
        mo["at"] = mk.at;
        mo["offset"] =
            vec_arr({static_cast<double>(mk.offset.x), static_cast<double>(mk.offset.y)});
        mo["size"] = static_cast<double>(mk.size);
        mo["length"] = static_cast<double>(mk.length);
        mo["angle"] = static_cast<double>(mk.angle);
        mo["color"] = vec_arr({static_cast<double>(mk.color.x), static_cast<double>(mk.color.y),
                               static_cast<double>(mk.color.z), static_cast<double>(mk.color.w)});
        mo["amount"] = static_cast<double>(mk.amount);
        mo["age"] = static_cast<double>(mk.age);
        mo["pattern"] = mk.pattern;
        mo["mirror"] = mk.mirror;
        mo["seed"] = static_cast<std::int64_t>(mk.seed);
        marks_arr.push_back(std::move(mo));
    }
    doc["marks"] = std::move(marks_arr);
    if (!face.shape_space.empty()) {
        doc["shape_space"] = face.shape_space;
    }
    if (!face.sculpt.empty()) {
        doc["sculpt"] = face.sculpt;
    }
    if (!face.identity.empty()) {
        json::Array id_arr;
        for (const auto& [k, v] : face.identity) {
            id_arr.push_back(kv_pair(k, static_cast<double>(v)));
        }
        doc["identity"] = std::move(id_arr);
    }
    if (!face.regions.empty()) {
        json::Array reg_arr;
        for (const auto& [k, v] : face.regions) {
            reg_arr.push_back(kv_pair(k, static_cast<double>(v)));
        }
        doc["regions"] = std::move(reg_arr);
    }
    if (!face.drags.empty()) {
        json::Array drag_arr;
        for (const world::FaceDrag& d : face.drags) {
            json::Value dobj = json::Object{};
            dobj["landmark"] = d.landmark;
            dobj["offset_mm"] =
                vec_arr({static_cast<double>(d.offset_mm.x), static_cast<double>(d.offset_mm.y),
                         static_cast<double>(d.offset_mm.z)});
            drag_arr.push_back(std::move(dobj));
        }
        doc["drags"] = std::move(drag_arr);
    }
    if (target_stats != nullptr && !target_stats->regions.empty()) {
        json::Array ts;
        for (const auto& [rname, rs] : target_stats->regions) {
            json::Value ro = json::Object{};
            ro["region"] = rname;
            ro["pore_mm"] = rs.pore_mm;
            ro["pore_spacing_mm"] = rs.pore_spacing_mm;
            ro["gloss"] = rs.gloss;
            ro["colour_mean"] = vec_arr({static_cast<double>(rs.colour_mean.x),
                                         static_cast<double>(rs.colour_mean.y),
                                         static_cast<double>(rs.colour_mean.z)});
            ts.push_back(std::move(ro));
        }
        doc["skin_targets"] = std::move(ts);
    }
    return sha256_hex(json::write(doc, json::Style::Compact)).substr(0, 16);
}

world::SkinCanvas skin_canvas(const FaceBase& base, const StandardHead& head, int size) {
    world::SkinCanvas canvas;
    if (size <= 0 || head.model.meshes.empty() || head.model.meshes[0].surfaces.empty()) {
        return canvas;
    }
    const auto sz = static_cast<std::uint32_t>(size);
    canvas.size = size;
    canvas.texels.resize(std::size_t{sz} * sz);

    const ModelSurface& skin = head.model.meshes[0].surfaces[0];
    const std::size_t vcount = skin.vertices.size();

    constexpr std::array<std::string_view, 6> kCreaseExprs{"browInnerUp",     "mouthSmileLeft",
                                                           "mouthSmileRight", "eyeSquintLeft",
                                                           "eyeSquintRight",  "jawOpen"};
    std::vector<std::size_t> expr_indices;
    for (std::size_t e = 0; e < base.expressions.size(); ++e) {
        if (std::ranges::find(kCreaseExprs, base.expressions[e].name) != kCreaseExprs.end()) {
            expr_indices.push_back(e);
        }
    }

    std::vector<std::vector<std::array<double, 3>>> expr_offsets(
        expr_indices.size(), std::vector<std::array<double, 3>>(vcount, {0.0, 0.0, 0.0}));
    for (std::size_t k = 0; k < expr_indices.size(); ++k) {
        const FaceMode& fm = base.expressions[expr_indices[k]];
        const std::size_t n = std::min(fm.vertices.size(), fm.offsets.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (fm.vertices[i] < vcount) {
                expr_offsets[k][fm.vertices[i]] = {static_cast<double>(fm.offsets[i].x),
                                                   static_cast<double>(fm.offsets[i].y),
                                                   static_cast<double>(fm.offsets[i].z)};
            }
        }
    }

    std::vector<Vec3> v_tension(vcount, Vec3{0.0F, 1.0F, 0.0F});
    std::vector<float> v_crease(vcount, 0.0F);
    const std::size_t tri_count = skin.indices.empty() ? (vcount / 3U) : (skin.indices.size() / 3U);
    const auto idx_of = [&](std::size_t k) -> std::size_t {
        return skin.indices.empty() ? k : skin.indices[k];
    };

    if (!expr_indices.empty()) {
        std::vector<double> best_comp(vcount, 0.0);
        for (std::size_t t = 0; t < tri_count; ++t) {
            const std::array<std::size_t, 3> tri{idx_of(t * 3U), idx_of((t * 3U) + 1U),
                                                 idx_of((t * 3U) + 2U)};
            if (tri[0] >= vcount || tri[1] >= vcount || tri[2] >= vcount) {
                continue;
            }
            for (int e = 0; e < 3; ++e) {
                const std::size_t a = tri[static_cast<std::size_t>(e)];
                const std::size_t b = tri[static_cast<std::size_t>((e + 1) % 3)];
                const std::array<double, 3> rest_edge{
                    static_cast<double>(skin.vertices[b].position[0]) -
                        static_cast<double>(skin.vertices[a].position[0]),
                    static_cast<double>(skin.vertices[b].position[1]) -
                        static_cast<double>(skin.vertices[a].position[1]),
                    static_cast<double>(skin.vertices[b].position[2]) -
                        static_cast<double>(skin.vertices[a].position[2])};
                const double rest_len = vec3_len(rest_edge);
                if (rest_len < 1e-6) {
                    continue;
                }
                const std::array<double, 3> unit_edge{
                    rest_edge[0] / rest_len, rest_edge[1] / rest_len, rest_edge[2] / rest_len};
                for (std::size_t ek = 0; ek < expr_indices.size(); ++ek) {
                    const auto& da = expr_offsets[ek][a];
                    const auto& db = expr_offsets[ek][b];
                    if (da[0] == 0.0 && da[1] == 0.0 && da[2] == 0.0 && db[0] == 0.0 &&
                        db[1] == 0.0 && db[2] == 0.0) {
                        continue;
                    }
                    const std::array<double, 3> def_edge{rest_edge[0] + db[0] - da[0],
                                                         rest_edge[1] + db[1] - da[1],
                                                         rest_edge[2] + db[2] - da[2]};
                    const double comp = std::max(0.0, (rest_len - vec3_len(def_edge)) / rest_len);
                    for (const std::size_t v : {a, b}) {
                        if (comp > best_comp[v]) {
                            best_comp[v] = comp;
                            v_tension[v] = {static_cast<real_t>(unit_edge[0]),
                                            static_cast<real_t>(unit_edge[1]),
                                            static_cast<real_t>(unit_edge[2])};
                            v_crease[v] = static_cast<float>(std::clamp(comp * 4.0, 0.0, 1.0));
                        }
                    }
                }
            }
        }
    }

    std::vector<float> v_beard(vcount, 0.0F);
    for (std::size_t v = 0; v < vcount && v < base.regions.size(); ++v) {
        const FaceRegion reg = base.regions[v];
        if (reg == FaceRegion::Chin || reg == FaceRegion::Jaw) {
            v_beard[v] = 1.0F;
        } else if (reg == FaceRegion::Cheeks) {
            v_beard[v] = 0.45F;
        }
    }

    const auto& lm_names = world::standard_landmark_names();
    for (std::size_t i = 0; i < lm_names.size() && i < head.landmarks.size(); ++i) {
        const std::uint32_t vi = head.landmarks[i];
        if (vi < head.rest.size()) {
            const Vec3 p = head.rest[vi];
            canvas.landmarks_mm.emplace_back(std::string(lm_names[i]),
                                             Vec3{p.x * 1000.0F, p.y * 1000.0F, p.z * 1000.0F});
        }
    }

    const auto reg_of = [&](std::size_t v) -> std::uint8_t {
        return v < base.regions.size() ? static_cast<std::uint8_t>(base.regions[v]) : 255U;
    };

    for (std::size_t t = 0; t < tri_count; ++t) {
        const std::size_t i0 = idx_of(t * 3U);
        const std::size_t i1 = idx_of((t * 3U) + 1U);
        const std::size_t i2 = idx_of((t * 3U) + 2U);
        if (i0 >= vcount || i1 >= vcount || i2 >= vcount) {
            continue;
        }
        const auto& v0 = skin.vertices[i0];
        const auto& v1 = skin.vertices[i1];
        const auto& v2 = skin.vertices[i2];
        const float x0 = v0.uv[0] * static_cast<float>(sz);
        const float y0 = v0.uv[1] * static_cast<float>(sz);
        const float x1 = v1.uv[0] * static_cast<float>(sz);
        const float y1 = v1.uv[1] * static_cast<float>(sz);
        const float x2 = v2.uv[0] * static_cast<float>(sz);
        const float y2 = v2.uv[1] * static_cast<float>(sz);
        const float area = ((x1 - x0) * (y2 - y0)) - ((x2 - x0) * (y1 - y0));
        if (std::abs(area) < 1e-6F) {
            continue;
        }
        const float inv_area = 1.0F / area;
        const int min_x = std::clamp(static_cast<int>(std::floor(std::min({x0, x1, x2}))), 0,
                                     static_cast<int>(sz - 1U));
        const int max_x = std::clamp(static_cast<int>(std::ceil(std::max({x0, x1, x2}))), 0,
                                     static_cast<int>(sz - 1U));
        const int min_y = std::clamp(static_cast<int>(std::floor(std::min({y0, y1, y2}))), 0,
                                     static_cast<int>(sz - 1U));
        const int max_y = std::clamp(static_cast<int>(std::ceil(std::max({y0, y1, y2}))), 0,
                                     static_cast<int>(sz - 1U));
        const std::uint8_t r0 = reg_of(i0);
        const std::uint8_t r1 = reg_of(i1);
        const std::uint8_t r2 = reg_of(i2);
        for (int py = min_y; py <= max_y; ++py) {
            const float cy = static_cast<float>(py) + 0.5F;
            for (int px = min_x; px <= max_x; ++px) {
                const float cx = static_cast<float>(px) + 0.5F;
                const float w0 = (((x1 - cx) * (y2 - cy)) - ((x2 - cx) * (y1 - cy))) * inv_area;
                const float w1 = (((x2 - cx) * (y0 - cy)) - ((x0 - cx) * (y2 - cy))) * inv_area;
                const float w2 = 1.0F - w0 - w1;
                if (w0 < -1e-4F || w1 < -1e-4F || w2 < -1e-4F) {
                    continue;
                }
                world::SkinTexel& dst =
                    canvas
                        .texels[(static_cast<std::size_t>(py) * sz) + static_cast<std::size_t>(px)];
                std::uint8_t reg = r0;
                if (w1 >= w0 && w1 >= w2) {
                    reg = r1;
                } else if (w2 >= w0 && w2 >= w1) {
                    reg = r2;
                }
                dst.region = reg;
                dst.position_mm = {
                    static_cast<real_t>(
                        ((v0.position[0] * w0) + (v1.position[0] * w1) + (v2.position[0] * w2)) *
                        1000.0F),
                    static_cast<real_t>(
                        ((v0.position[1] * w0) + (v1.position[1] * w1) + (v2.position[1] * w2)) *
                        1000.0F),
                    static_cast<real_t>(
                        ((v0.position[2] * w0) + (v1.position[2] * w1) + (v2.position[2] * w2)) *
                        1000.0F)};
                dst.tension = (v_tension[i0] * w0) + (v_tension[i1] * w1) + (v_tension[i2] * w2);
                dst.crease = (v_crease[i0] * w0) + (v_crease[i1] * w1) + (v_crease[i2] * w2);
                dst.beard = (v_beard[i0] * w0) + (v_beard[i1] * w1) + (v_beard[i2] * w2);
            }
        }
    }
    return canvas;
}

Result<world::PaintedSkin> painted_face_maps(const FaceBase& base, const StandardHead& head,
                                             const world::CharacterFace& face, int size,
                                             jobs::Pool* pool, const SkinStatistics* target_stats) {
    int use_size = 2048;
    if (size > 0) {
        use_size = size;
    } else if (face.skin.resolution > 0U) {
        use_size = static_cast<int>(face.skin.resolution);
    }
    if (!valid_skin_resolution(use_size)) {
        return make_error(ErrorCode::InvalidArgument,
                          "/skin/resolution: must be one of 512, 1024, 2048, 4096, 8192 (got " +
                              std::to_string(use_size) + ")");
    }
    std::vector<std::pair<std::uint8_t, world::SkinRegionTargets>> targets;
    if (target_stats != nullptr) {
        const Vec3 base_tone_rgb = world::skin_reflectance(
            world::skin_layers(face.tone, static_cast<std::uint8_t>(FaceRegion::Cheeks), face.age));
        for (const auto& [rname, rs] : target_stats->regions) {
            const auto reg = face_region_from_name(rname);
            if (!reg) {
                continue;
            }
            world::SkinRegionTargets tgt;
            if (rs.pore_mm > 0.0) {
                tgt.pore_mm = static_cast<float>(rs.pore_mm);
            }
            if (rs.pore_spacing_mm > 0.0) {
                tgt.pore_spacing_mm = static_cast<float>(rs.pore_spacing_mm);
            }
            if (rs.gloss > 0.0 && rs.gloss < 1.0) {
                tgt.roughness = static_cast<float>(std::clamp(1.0 - rs.gloss, 0.12, 0.92));
            }
            if (rs.colour_mean.x > 0.0F || rs.colour_mean.y > 0.0F || rs.colour_mean.z > 0.0F) {
                tgt.colour_offset = (rs.colour_mean - base_tone_rgb) * 0.25F;
            }
            targets.emplace_back(static_cast<std::uint8_t>(*reg), tgt);
        }
    }

    const auto paint_fn = [&]() -> Result<world::PaintedSkin> {
        const world::SkinCanvas canvas = skin_canvas(base, head, use_size);
        return world::paint_skin(canvas, face, pool, targets);
    };

    PaintedSkinCacheHook hook;
    {
        const std::scoped_lock lock(cache_mutex());
        hook = cache_hook();
    }
    if (hook) {
        const std::string key = painted_skin_cache_key(base, face, use_size, target_stats);
        auto cached = hook(key, paint_fn);
        if (!cached) {
            return cached.error();
        }
        auto& maybe_skin = cached.value();
        if (maybe_skin.has_value()) {
            return std::move(*maybe_skin);
        }
    }
    return paint_fn();
}

}
