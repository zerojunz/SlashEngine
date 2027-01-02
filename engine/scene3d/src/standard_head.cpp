#include "slash/scene3d/standard_head.hpp"

#include "slash/core/jobs.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/platform/process.hpp"
#include "slash/render/image.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/painted_face.hpp"
#include "slash/scene3d/shape_space.hpp"
#include "slash/world/painted_skin.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::scene3d {
namespace {

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
};

Vec3d to_d(Vec3 v) {
    return {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
}

Vec3 from_d(Vec3d v) {
    return {static_cast<real_t>(v.x), static_cast<real_t>(v.y), static_cast<real_t>(v.z)};
}

Vec3d operator+(Vec3d a, Vec3d b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

Vec3d operator-(Vec3d a, Vec3d b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

Vec3d operator*(Vec3d a, double s) {
    return {a.x * s, a.y * s, a.z * s};
}

double dot_d(Vec3d a, Vec3d b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

double len_d(Vec3d a) {
    return std::sqrt(dot_d(a, a));
}

Vec3d mode_delta_at(const FaceMode& mode, std::uint32_t vertex) {
    const auto it = std::ranges::lower_bound(mode.vertices, vertex);
    if (it == mode.vertices.end() || *it != vertex) {
        return {};
    }
    const auto idx = static_cast<std::size_t>(it - mode.vertices.begin());
    if (idx >= mode.offsets.size()) {
        return {};
    }
    return to_d(mode.offsets[idx]);
}

Vec3d cross_d(Vec3d a, Vec3d b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

Vec3d round_f32(Vec3d a) {
    return {static_cast<double>(static_cast<float>(a.x)),
            static_cast<double>(static_cast<float>(a.y)),
            static_cast<double>(static_cast<float>(a.z))};
}

struct SkinCheckData {
    std::size_t vcount = 0;
    std::vector<std::array<std::uint32_t, 3>> tris;
    std::vector<Vec3d> rest_normals;
    std::vector<double> rest_n2;
};

SkinCheckData build_skin_check_data(const FaceBase& base, std::span<const Vec3> base_pos) {
    SkinCheckData out;
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return out;
    }
    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    out.vcount = skin.vertices.size();
    out.tris.reserve(skin.indices.size() / 3);
    out.rest_normals.reserve(skin.indices.size() / 3);
    out.rest_n2.reserve(skin.indices.size() / 3);
    for (std::size_t i = 0; i + 2 < skin.indices.size(); i += 3) {
        const std::uint32_t a = skin.indices[i + 0];
        const std::uint32_t b = skin.indices[i + 1];
        const std::uint32_t c = skin.indices[i + 2];
        if (a >= out.vcount || b >= out.vcount || c >= out.vcount) {
            continue;
        }
        const Vec3d pa = round_f32(to_d(base_pos[a]));
        const Vec3d pb = round_f32(to_d(base_pos[b]));
        const Vec3d pc = round_f32(to_d(base_pos[c]));
        const Vec3d rn = cross_d(pb - pa, pc - pa);
        const double rn2 = dot_d(rn, rn);
        if (rn2 <= 1e-18) {
            continue;
        }
        out.tris.push_back({a, b, c});
        out.rest_normals.push_back(rn);
        out.rest_n2.push_back(rn2);
    }
    return out;
}

double scale_non_inverting_delta(std::span<const Vec3> base_pos, const SkinCheckData& skin,
                                 std::span<const Vec3d> cur_delta,
                                 std::span<const Vec3d> step_delta) {
    if (skin.tris.empty()) {
        return 1.0;
    }
    std::vector<std::size_t> active;
    active.reserve(skin.tris.size());
    for (std::size_t ti = 0; ti < skin.tris.size(); ++ti) {
        const auto& t = skin.tris[ti];
        const Vec3d da = step_delta[t[0]];
        const Vec3d db = step_delta[t[1]];
        const Vec3d dc = step_delta[t[2]];
        if (da.x == 0.0 && da.y == 0.0 && da.z == 0.0 && db.x == 0.0 && db.y == 0.0 &&
            db.z == 0.0 && dc.x == 0.0 && dc.y == 0.0 && dc.z == 0.0) {
            continue;
        }
        const Vec3d ca = round_f32(to_d(base_pos[t[0]]) + cur_delta[t[0]]);
        const Vec3d cb = round_f32(to_d(base_pos[t[1]]) + cur_delta[t[1]]);
        const Vec3d cc = round_f32(to_d(base_pos[t[2]]) + cur_delta[t[2]]);
        const Vec3d cn = cross_d(cb - ca, cc - ca);
        if (dot_d(skin.rest_normals[ti], cn) > 1e-6 * skin.rest_n2[ti]) {
            active.push_back(ti);
        }
    }
    if (active.empty()) {
        return 1.0;
    }
    const auto is_valid = [&](double scale) -> bool {
        return std::ranges::all_of(active, [&](std::size_t ti) {
            const auto& t = skin.tris[ti];
            const Vec3d pa =
                round_f32(to_d(base_pos[t[0]]) + cur_delta[t[0]] + (step_delta[t[0]] * scale));
            const Vec3d pb =
                round_f32(to_d(base_pos[t[1]]) + cur_delta[t[1]] + (step_delta[t[1]] * scale));
            const Vec3d pc =
                round_f32(to_d(base_pos[t[2]]) + cur_delta[t[2]] + (step_delta[t[2]] * scale));
            const Vec3d dn = cross_d(pb - pa, pc - pa);
            return dot_d(skin.rest_normals[ti], dn) > 1e-6 * skin.rest_n2[ti];
        });
    };
    if (is_valid(1.0)) {
        return 1.0;
    }
    double lo = 0.0;
    double hi = 1.0;
    for (int it = 0; it < 24; ++it) {
        const double mid = 0.5 * (lo + hi);
        if (is_valid(mid)) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

double add_brow_tilt_delta(const FaceBase& base, std::span<const Vec3> base_pos, double alias_val,
                           std::span<Vec3d> out_delta) {
    if (alias_val == 0.0 || base.identity.empty() || base.rest.meshes.empty() ||
        base.rest.meshes[0].surfaces.empty()) {
        return 0.0;
    }
    const auto& names = world::standard_landmark_names();
    const auto find_lm = [&](std::string_view key) -> std::optional<std::uint32_t> {
        for (std::size_t i = 0; i < names.size() && i < base.landmarks.size(); ++i) {
            if (names[i] == key) {
                return base.landmarks[i];
            }
        }
        return std::nullopt;
    };
    const auto bl4 = find_lm("brow_l_4");
    const auto br4 = find_lm("brow_r_4");
    const auto bl2 = find_lm("brow_l_2");
    const auto br2 = find_lm("brow_r_2");
    if (!bl4 || !br4 || !bl2 || !br2) {
        return 0.0;
    }
    const std::size_t skin_count = base.rest.meshes[0].surfaces[0].vertices.size();
    const Vec3d p_bl4 = to_d(base_pos[*bl4]);
    const Vec3d p_br4 = to_d(base_pos[*br4]);
    constexpr double kRadius = 0.015;
    std::vector<float> falloff(skin_count, 0.0F);
    for (std::size_t v = 0; v < skin_count; ++v) {
        const Vec3d p = to_d(base_pos[v]);
        const double d = std::min(len_d(p - p_bl4), len_d(p - p_br4));
        if (d < kRadius) {
            const Vec2f cs = slash::cos_sin(static_cast<float>((std::numbers::pi * d) / kRadius));
            falloff[v] = static_cast<float>(0.5 * (1.0 + static_cast<double>(cs.x)));
        }
    }
    const std::size_t n_modes = base.identity.size();
    std::vector<double> grad(n_modes, 0.0);
    std::vector<double> diff_row(n_modes, 0.0);
    for (std::size_t m = 0; m < n_modes; ++m) {
        const auto sig = static_cast<double>(base.identity[m].sigma);
        const Vec3d dl = mode_delta_at(base.identity[m], *bl4) * sig;
        const Vec3d dr = mode_delta_at(base.identity[m], *br4) * sig;
        const Vec3d ml =
            mode_delta_at(base.identity[m], *bl2) * (sig * static_cast<double>(falloff[*bl2]));
        const Vec3d mr =
            mode_delta_at(base.identity[m], *br2) * (sig * static_cast<double>(falloff[*br2]));
        grad[m] = 0.5 * (dl.y + dr.y) * 1000.0;
        diff_row[m] = (ml.y - mr.y) * 1000.0;
    }
    const double raw_sq = ordered_dot(grad, grad);
    if (raw_sq < 1e-6) {
        return 0.0;
    }
    const double sigma_mm = std::sqrt(raw_sq);
    DenseMatrix a;
    a.rows = static_cast<int>(n_modes);
    a.cols = static_cast<int>(n_modes);
    a.values.assign(n_modes * n_modes, 0.0);
    const double ridge = 1e-5 * std::max(1.0, raw_sq);
    for (std::size_t r = 0; r < n_modes; ++r) {
        a.values[(r * n_modes) + r] = ridge;
        for (std::size_t c = 0; c < n_modes; ++c) {
            a.values[(r * n_modes) + c] += diff_row[r] * diff_row[c];
        }
    }
    const auto solved = solve_spd(std::move(a), grad);
    if (!solved) {
        return 0.0;
    }
    const double resp = ordered_dot(grad, solved.value());
    if (resp <= 1e-9 || !std::isfinite(resp)) {
        return 0.0;
    }
    std::vector<double> dir(n_modes, 0.0);
    for (std::size_t m = 0; m < n_modes; ++m) {
        dir[m] = solved.value()[m] / resp;
    }
    const double dir_norm = std::sqrt(std::max(0.0, ordered_dot(dir, dir)));
    if (dir_norm <= 1e-9 || !std::isfinite(dir_norm)) {
        return 0.0;
    }
    const double safe_span = std::min(3.0 * sigma_mm, 3.0 / dir_norm);
    const double target_mm = alias_val * safe_span;
    for (std::size_t m = 0; m < n_modes; ++m) {
        const double wm = dir[m] * target_mm;
        if (wm == 0.0) {
            continue;
        }
        const double scale = wm * static_cast<double>(base.identity[m].sigma);
        const FaceMode& mode = base.identity[m];
        const std::size_t cnt = std::min(mode.vertices.size(), mode.offsets.size());
        for (std::size_t k = 0; k < cnt; ++k) {
            const std::uint32_t v = mode.vertices[k];
            if (v < skin_count && falloff[v] != 0.0F) {
                const double factor = scale * static_cast<double>(falloff[v]);
                out_delta[v] = out_delta[v] + (to_d(mode.offsets[k]) * factor);
            }
        }
    }
    return std::abs(target_mm) / sigma_mm;
}

void add_slider_deltas(const FaceBase& base, const std::vector<RegionSlider>& sliders,
                       std::span<const double> slider_vals, std::size_t vcount,
                       std::span<Vec3d> out_delta) {
    const std::size_t n_modes = base.identity.size();
    std::vector<float> dense_falloff(vcount, 0.0F);
    for (std::size_t s = 0; s < slider_vals.size() && s < sliders.size(); ++s) {
        const double val = slider_vals[s];
        if (val == 0.0 || sliders[s].sigma <= 0.0 || sliders[s].direction.empty()) {
            continue;
        }
        const RegionSlider& slider = sliders[s];
        for (std::size_t i = 0; i < slider.vertices.size() && i < slider.falloff.size(); ++i) {
            if (slider.vertices[i] < vcount) {
                dense_falloff[slider.vertices[i]] = slider.falloff[i];
            }
        }
        for (std::size_t m = 0; m < n_modes && m < slider.direction.size(); ++m) {
            const double scale =
                val * slider.direction[m] * static_cast<double>(base.identity[m].sigma);
            if (scale == 0.0) {
                continue;
            }
            const FaceMode& mode = base.identity[m];
            const std::size_t count = std::min(mode.vertices.size(), mode.offsets.size());
            for (std::size_t k = 0; k < count; ++k) {
                const std::uint32_t v = mode.vertices[k];
                if (v < vcount && dense_falloff[v] != 0.0F) {
                    const double factor = scale * static_cast<double>(dense_falloff[v]);
                    out_delta[v] = out_delta[v] + (to_d(mode.offsets[k]) * factor);
                }
            }
        }
        for (const std::uint32_t sv : slider.vertices) {
            if (sv < vcount) {
                dense_falloff[sv] = 0.0F;
            }
        }
    }
}

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

std::uint64_t hash_str_64(std::string_view text) {
    std::uint64_t h = 14695981039346656037ULL;
    for (const char c : text) {
        h ^= static_cast<std::uint64_t>(static_cast<unsigned char>(c));
        h *= 1099511628211ULL;
    }
    return h;
}

double signed_unit_hash(std::uint32_t seed, std::string_view key) {
    const std::uint64_t h =
        splitmix64((static_cast<std::uint64_t>(seed) << 32U) ^ hash_str_64(key));
    const double u = static_cast<double>(h >> 11U) * (1.0 / 9007199254740992.0);
    return (u * 2.0) - 1.0;
}

std::string format_sigmas(double sigmas) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", sigmas);
    return {buf};
}

std::optional<std::size_t> landmark_index_by_name(std::string_view name) {
    const auto& names = world::standard_landmark_names();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == name) {
            return i;
        }
    }
    return std::nullopt;
}

}

Result<StandardHead> build_standard_head(const FaceBase& base, const world::CharacterFace& face,
                                         const ModelReader& read) {
    if (base.rest.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no head mesh");
    }

    const std::size_t vcount = base.vertex_count();
    std::optional<ShapeSpace> loaded_space;
    if (!face.shape_space.empty()) {
        if (!read) {
            return make_error(ErrorCode::InvalidArgument,
                              "/shape_space: project file reader is required to load \"" +
                                  face.shape_space + "\"");
        }
        auto sp = read_shape_space(face.shape_space, read);
        if (!sp) {
            return make_error(sp.error().code, "/shape_space: " + sp.error().message);
        }
        if (sp.value().base_key != base.key) {
            return make_error(ErrorCode::InvalidArgument,
                              "/shape_space: learned on base \"" + sp.value().base_key +
                                  "\", current base is \"" + base.key + "\"");
        }
        for (const FaceMode& m : sp.value().modes) {
            for (const std::uint32_t v : m.vertices) {
                if (v >= vcount) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "/shape_space: vertex index out of range for base");
                }
            }
        }
        loaded_space = std::move(sp).value();
    }

    const std::vector<FaceMode>& active_modes = loaded_space ? loaded_space->modes : base.identity;
    const std::size_t n_modes = active_modes.size();
    const std::vector<Vec3> base_pos = base_rest_positions(base);
    if (base_pos.size() != vcount) {
        return make_error(ErrorCode::InvalidArgument, "face base vertex count mismatch");
    }

    StandardHead out;
    out.weights.assign(n_modes, 0.0);
    out.mode_names.reserve(n_modes);
    for (const std::string& wmsg : face.warnings) {
        out.warnings.push_back({.pointer = "", .message = wmsg, .sigmas = 0.0});
    }

    std::vector<std::string_view> mode_names;
    mode_names.reserve(n_modes);
    for (const FaceMode& m : active_modes) {
        mode_names.push_back(m.name);
        out.mode_names.push_back(m.name);
    }

    for (const auto& [name, val] : face.identity) {
        std::optional<std::size_t> found;
        for (std::size_t m = 0; m < n_modes; ++m) {
            if (active_modes[m].name == name) {
                found = m;
                break;
            }
        }
        if (!found) {
            std::string msg = "/identity/";
            msg += name;
            msg += ": unknown identity mode \"";
            msg += name;
            msg += '"';
            if (const std::string_view hint = closest_match(name, mode_names); !hint.empty()) {
                msg += "; did you mean ";
                msg += hint;
                msg += '?';
            }
            return make_error(ErrorCode::InvalidArgument, msg);
        }
        const auto w = static_cast<double>(val);
        out.weights[*found] += w;
        const double abs_w = std::abs(w);
        if (abs_w > 3.0) {
            out.warnings.push_back({.pointer = "/identity/" + name,
                                    .message = name + " is " + format_sigmas(abs_w) +
                                               " sigma from the mean (range +/-3 sigma)",
                                    .sigmas = abs_w});
        }
    }

    const std::vector<RegionSlider> local_sliders =
        base.region_sliders.empty() ? build_region_sliders(base) : base.region_sliders;
    const auto& slider_defs = world::face_sliders();
    std::vector<double> slider_vals(slider_defs.size(), 0.0);
    double brow_tilt_val = 0.0;

    for (const auto& [name, val] : face.regions) {
        const auto v = static_cast<double>(val);
        if (const auto direct = world::face_slider_index(name)) {
            if (*direct < local_sliders.size() && local_sliders[*direct].sigma > 0.0) {
                slider_vals[*direct] += v;
                const double sigs = std::abs(v) / local_sliders[*direct].sigma;
                if (sigs > 3.0) {
                    out.warnings.push_back({.pointer = "/regions/" + name,
                                            .message = name + " is " + format_sigmas(sigs) +
                                                       " sigma from the mean (range +/-3 sigma)",
                                            .sigmas = sigs});
                }
            } else {
                out.warnings.push_back({.pointer = "/regions/" + name,
                                        .message = name + " is unavailable on this head base",
                                        .sigmas = 0.0});
            }
        } else {
            const auto targets = world::face_slider_alias_targets(name);
            if (targets.empty()) {
                std::string msg = "/regions/";
                msg += name;
                msg += ": unknown region slider \"";
                msg += name;
                msg += '"';
                return make_error(ErrorCode::InvalidArgument, msg);
            }
            if (name == "brow.tilt") {
                brow_tilt_val += v;
            } else {
                double max_sigs = 0.0;
                for (const std::string_view tname : targets) {
                    if (const auto tidx = world::face_slider_index(tname);
                        tidx && *tidx < local_sliders.size() && local_sliders[*tidx].sigma > 0.0) {
                        const double span = local_sliders[*tidx].safe_limit > 0.0
                                                ? local_sliders[*tidx].safe_limit
                                                : (3.0 * local_sliders[*tidx].sigma);
                        const double delta_val = v * span;
                        slider_vals[*tidx] += delta_val;
                        max_sigs =
                            std::max(max_sigs, std::abs(delta_val) / local_sliders[*tidx].sigma);
                    }
                }
                if (std::abs(v) > 1.0) {
                    out.warnings.push_back({.pointer = "/regions/" + name,
                                            .message = name + " exceeds alias range [-1, 1] (" +
                                                       format_sigmas(std::abs(v)) +
                                                       "x safe_limit, " + format_sigmas(max_sigs) +
                                                       " sigma from the mean)",
                                            .sigmas = max_sigs});
                }
            }
        }
    }

    const SkinCheckData skin_check = build_skin_check_data(base, base_pos);

    bool any_delta = false;
    std::vector<Vec3d> accum_delta(vcount, Vec3d{});
    for (std::size_t m = 0; m < n_modes; ++m) {
        const double w = out.weights[m];
        if (w == 0.0) {
            continue;
        }
        any_delta = true;
        const double scale = w * static_cast<double>(active_modes[m].sigma);
        const FaceMode& mode = active_modes[m];
        const std::size_t count = std::min(mode.vertices.size(), mode.offsets.size());
        for (std::size_t k = 0; k < count; ++k) {
            const std::uint32_t v = mode.vertices[k];
            if (v < vcount) {
                accum_delta[v] = accum_delta[v] + (to_d(mode.offsets[k]) * scale);
            }
        }
    }

    const bool has_regions =
        brow_tilt_val != 0.0 || std::ranges::any_of(slider_vals, [](double x) { return x != 0.0; });
    if (has_regions) {
        std::vector<Vec3d> region_delta(vcount, Vec3d{});
        add_slider_deltas(base, local_sliders, slider_vals, vcount, region_delta);
        if (brow_tilt_val != 0.0) {
            const double brow_sigs =
                add_brow_tilt_delta(base, base_pos, brow_tilt_val, region_delta);
            if (std::abs(brow_tilt_val) > 1.0) {
                out.warnings.push_back({.pointer = "/regions/brow.tilt",
                                        .message = "brow.tilt exceeds alias range [-1, 1] (" +
                                                   format_sigmas(std::abs(brow_tilt_val)) +
                                                   "x safe_limit, " + format_sigmas(brow_sigs) +
                                                   " sigma from the mean)",
                                        .sigmas = brow_sigs});
            }
        }
        const double region_scale =
            scale_non_inverting_delta(base_pos, skin_check, accum_delta, region_delta);
        if (region_scale > 0.0) {
            any_delta = true;
            for (std::size_t v = 0; v < vcount; ++v) {
                if (region_delta[v].x != 0.0 || region_delta[v].y != 0.0 ||
                    region_delta[v].z != 0.0) {
                    accum_delta[v] = accum_delta[v] + (region_delta[v] * region_scale);
                }
            }
        }
    }

    if (!face.drags.empty() && n_modes > 0) {
        const std::size_t n_drags = face.drags.size();
        std::vector<std::uint32_t> drag_verts(n_drags, 0U);
        std::vector<Vec3d> drag_targets_mm(n_drags);
        for (std::size_t i = 0; i < n_drags; ++i) {
            const auto lidx = landmark_index_by_name(face.drags[i].landmark);
            if (!lidx || *lidx >= base.landmarks.size()) {
                return make_error(ErrorCode::InvalidArgument, "/drags/" + std::to_string(i) +
                                                                  "/landmark: unknown landmark \"" +
                                                                  face.drags[i].landmark + "\"");
            }
            drag_verts[i] = base.landmarks[*lidx];
            drag_targets_mm[i] = to_d(face.drags[i].offset_mm);
        }

        DenseMatrix ata;
        ata.rows = static_cast<int>(n_modes);
        ata.cols = static_cast<int>(n_modes);
        ata.values.assign(n_modes * n_modes, 0.0);
        for (std::size_t m = 0; m < n_modes; ++m) {
            ata.values[(m * n_modes) + m] = 0.01;
        }
        std::vector<double> atb(n_modes, 0.0);

        for (std::size_t i = 0; i < n_drags; ++i) {
            const std::uint32_t v = drag_verts[i];
            const Vec3d cur_mm = accum_delta[v] * 1000.0;
            const Vec3d need_mm = drag_targets_mm[i] - cur_mm;
            std::vector<Vec3d> col_mm(n_modes);
            for (std::size_t m = 0; m < n_modes; ++m) {
                col_mm[m] = mode_delta_at(active_modes[m], v) *
                            (static_cast<double>(active_modes[m].sigma) * 1000.0);
            }
            for (std::size_t r = 0; r < n_modes; ++r) {
                atb[r] += dot_d(col_mm[r], need_mm);
                for (std::size_t c = 0; c < n_modes; ++c) {
                    ata.values[(r * n_modes) + c] += dot_d(col_mm[r], col_mm[c]);
                }
            }
        }

        const auto solved = solve_spd(std::move(ata), atb);
        std::vector<double> drag_w(n_modes, 0.0);
        if (solved) {
            drag_w = solved.value();
        }

        std::vector<Vec3d> drag_delta(vcount, Vec3d{});
        for (std::size_t m = 0; m < n_modes; ++m) {
            if (drag_w[m] == 0.0) {
                continue;
            }
            const double scale = drag_w[m] * static_cast<double>(active_modes[m].sigma);
            const FaceMode& mode = active_modes[m];
            const std::size_t count = std::min(mode.vertices.size(), mode.offsets.size());
            for (std::size_t k = 0; k < count; ++k) {
                const std::uint32_t v = mode.vertices[k];
                if (v < vcount) {
                    drag_delta[v] = drag_delta[v] + (to_d(mode.offsets[k]) * scale);
                }
            }
        }
        const double drag_scale =
            scale_non_inverting_delta(base_pos, skin_check, accum_delta, drag_delta);
        double max_drag_sigma = 0.0;
        for (std::size_t m = 0; m < n_modes; ++m) {
            out.weights[m] += drag_w[m] * drag_scale;
            max_drag_sigma = std::max(max_drag_sigma, std::abs(out.weights[m]));
        }
        if (drag_scale > 0.0) {
            any_delta = true;
            for (std::size_t v = 0; v < vcount; ++v) {
                if (drag_delta[v].x != 0.0 || drag_delta[v].y != 0.0 || drag_delta[v].z != 0.0) {
                    accum_delta[v] = accum_delta[v] + (drag_delta[v] * drag_scale);
                }
            }
        }

        for (std::size_t i = 0; i < n_drags; ++i) {
            const Vec3d reached_mm = accum_delta[drag_verts[i]] * 1000.0;
            const double rem_mm = len_d(drag_targets_mm[i] - reached_mm);
            out.drags.push_back({.landmark = face.drags[i].landmark,
                                 .target_mm = face.drags[i].offset_mm,
                                 .remaining_mm = rem_mm});
            if (rem_mm > 0.1) {
                out.warnings.push_back({.pointer = "/drags/" + std::to_string(i),
                                        .message = "drag on " + face.drags[i].landmark + " has " +
                                                   format_sigmas(rem_mm) + " mm remaining",
                                        .sigmas = max_drag_sigma});
            } else if (max_drag_sigma > 3.0) {
                out.warnings.push_back({.pointer = "/drags/" + std::to_string(i),
                                        .message = "drag on " + face.drags[i].landmark +
                                                   " pushed identity weights to " +
                                                   format_sigmas(max_drag_sigma) + " sigma",
                                        .sigmas = max_drag_sigma});
            }
        }
    }

    if (!face.sculpt.empty()) {
        if (!read) {
            return make_error(ErrorCode::InvalidArgument,
                              "/sculpt: project file reader is required to load \"" + face.sculpt +
                                  "\"");
        }
        const auto bytes = read(face.sculpt);
        if (!bytes) {
            return make_error(bytes.error().code, "/sculpt: could not read \"" + face.sculpt +
                                                      "\": " + bytes.error().message);
        }
        const auto loaded = load_model(bytes.value(), face.sculpt, read);
        if (!loaded) {
            return make_error(loaded.error().code, "/sculpt: invalid glb \"" + face.sculpt +
                                                       "\": " + loaded.error().message);
        }
        if (loaded.value().meshes.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "/sculpt: \"" + face.sculpt + "\" contains no mesh");
        }
        std::size_t sculpt_vcount = 0;
        for (const ModelSurface& surf : loaded.value().meshes[0].surfaces) {
            sculpt_vcount += surf.vertices.size();
        }
        if (sculpt_vcount != vcount) {
            return make_error(ErrorCode::InvalidArgument,
                              "/sculpt: vertex count " + std::to_string(sculpt_vcount) +
                                  " does not match base vertex count " + std::to_string(vcount));
        }
        std::vector<Vec3d> sculpt_offsets(vcount, Vec3d{});
        std::size_t offset = 0;
        for (const ModelSurface& surf : loaded.value().meshes[0].surfaces) {
            if (surf.vertices.empty()) {
                continue;
            }
            if (surf.blend_shapes.size() != 1 ||
                surf.blend_shapes[0].positions.size() != surf.vertices.size()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "/sculpt: \"" + face.sculpt +
                                      "\" must contain exactly one morph target per surface");
            }
            for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
                const auto& d = surf.blend_shapes[0].positions[i];
                sculpt_offsets[offset + i] = {static_cast<double>(d[0]), static_cast<double>(d[1]),
                                              static_cast<double>(d[2])};
            }
            offset += surf.vertices.size();
        }

        for (std::size_t v = 0; v < vcount; ++v) {
            if (sculpt_offsets[v].x != 0.0 || sculpt_offsets[v].y != 0.0 ||
                sculpt_offsets[v].z != 0.0) {
                any_delta = true;
                accum_delta[v] = accum_delta[v] + sculpt_offsets[v];
            }
        }

        std::vector<Vec3d> ortho_res = sculpt_offsets;
        if (n_modes > 0) {
            DenseMatrix gram;
            gram.rows = static_cast<int>(n_modes);
            gram.cols = static_cast<int>(n_modes);
            gram.values.assign(n_modes * n_modes, 0.0);
            std::vector<double> rhs(n_modes, 0.0);

            std::vector<std::vector<std::pair<std::uint32_t, Vec3d>>> mode_sparse(n_modes);
            for (std::size_t m = 0; m < n_modes; ++m) {
                const FaceMode& mode = active_modes[m];
                const auto sig = static_cast<double>(mode.sigma);
                const std::size_t cnt = std::min(mode.vertices.size(), mode.offsets.size());
                mode_sparse[m].reserve(cnt);
                for (std::size_t k = 0; k < cnt; ++k) {
                    const std::uint32_t v = mode.vertices[k];
                    if (v < vcount) {
                        const Vec3d d = to_d(mode.offsets[k]) * sig;
                        mode_sparse[m].emplace_back(v, d);
                        rhs[m] += dot_d(d, sculpt_offsets[v]);
                    }
                }
            }
            for (std::size_t r = 0; r < n_modes; ++r) {
                gram.values[(r * n_modes) + r] = 1e-12;
                for (std::size_t c = r; c < n_modes; ++c) {
                    double acc = 0.0;
                    std::size_t ir = 0;
                    std::size_t ic = 0;
                    const auto& vr = mode_sparse[r];
                    const auto& vc = mode_sparse[c];
                    while (ir < vr.size() && ic < vc.size()) {
                        if (vr[ir].first == vc[ic].first) {
                            acc += dot_d(vr[ir].second, vc[ic].second);
                            ++ir;
                            ++ic;
                        } else if (vr[ir].first < vc[ic].first) {
                            ++ir;
                        } else {
                            ++ic;
                        }
                    }
                    gram.values[(r * n_modes) + c] += acc;
                    if (c != r) {
                        gram.values[(c * n_modes) + r] += acc;
                    }
                }
            }
            if (const auto coeff = solve_spd(std::move(gram), rhs); coeff) {
                for (std::size_t m = 0; m < n_modes; ++m) {
                    const double cm = coeff.value()[m];
                    if (cm == 0.0) {
                        continue;
                    }
                    for (const auto& [v, d] : mode_sparse[m]) {
                        ortho_res[v] = ortho_res[v] - (d * cm);
                    }
                }
            }
        }

        std::vector<double> moved_res_mm;
        for (std::size_t v = 0; v < vcount; ++v) {
            if (len_d(sculpt_offsets[v]) > 1e-9) {
                moved_res_mm.push_back(len_d(ortho_res[v]) * 1000.0);
            }
        }
        if (!moved_res_mm.empty()) {
            std::ranges::sort(moved_res_mm);
            const std::size_t p95 = static_cast<std::size_t>(
                std::min<std::size_t>(moved_res_mm.size() - 1,
                                      static_cast<std::size_t>(std::floor(
                                          0.95 * static_cast<double>(moved_res_mm.size() - 1)))));
            out.out_of_space_mm = moved_res_mm[p95];
        }
    }

    if (face.asymmetry > 0.0F) {
        const double asym = std::clamp(static_cast<double>(face.asymmetry), 0.0, 1.0);
        std::vector<double> asym_vals(slider_defs.size(), 0.0);
        for (std::size_t i = 0; i < slider_defs.size() && i < local_sliders.size(); ++i) {
            if (local_sliders[i].sigma <= 0.0) {
                continue;
            }
            const std::string_view sname = slider_defs[i].name;
            if (!sname.ends_with("_l") && !sname.ends_with("_r")) {
                continue;
            }
            const double delta_sig = 0.5 * asym * signed_unit_hash(face.seed, sname);
            asym_vals[i] = delta_sig * local_sliders[i].sigma;
        }
        std::vector<Vec3d> asym_delta(vcount, Vec3d{});
        add_slider_deltas(base, local_sliders, asym_vals, vcount, asym_delta);
        const double asym_scale =
            scale_non_inverting_delta(base_pos, skin_check, accum_delta, asym_delta);
        if (asym_scale > 0.0) {
            any_delta = true;
            for (std::size_t v = 0; v < vcount; ++v) {
                if (asym_delta[v].x != 0.0 || asym_delta[v].y != 0.0 || asym_delta[v].z != 0.0) {
                    accum_delta[v] = accum_delta[v] + (asym_delta[v] * asym_scale);
                }
            }
        }
    }

    out.rest = base_pos;
    out.landmarks = base.landmarks;
    if (any_delta) {
        for (std::size_t v = 0; v < vcount; ++v) {
            if (accum_delta[v].x != 0.0 || accum_delta[v].y != 0.0 || accum_delta[v].z != 0.0) {
                out.rest[v] = from_d(to_d(base_pos[v]) + accum_delta[v]);
            }
        }
    }

    out.model = base.rest;
    ModelMesh& mesh = out.model.meshes[0];
    std::vector<std::size_t> surf_starts(mesh.surfaces.size(), 0);
    std::size_t running = 0;
    for (std::size_t s = 0; s < mesh.surfaces.size(); ++s) {
        surf_starts[s] = running;
        if (any_delta) {
            for (std::size_t i = 0; i < mesh.surfaces[s].vertices.size(); ++i) {
                const Vec3& p = out.rest[running + i];
                mesh.surfaces[s].vertices[i].position = {to_float(p.x), to_float(p.y),
                                                         to_float(p.z)};
            }
        }
        running += mesh.surfaces[s].vertices.size();
    }

    mesh.blend_shapes.clear();
    mesh.blend_weights.clear();
    for (ModelSurface& s : mesh.surfaces) {
        s.blend_shapes.clear();
    }
    for (const FaceMode& expr : base.expressions) {
        mesh.blend_shapes.push_back(expr.name);
        for (ModelSurface& s : mesh.surfaces) {
            SurfaceBlendShape target;
            target.positions.assign(s.vertices.size(), {0.0F, 0.0F, 0.0F});
            s.blend_shapes.push_back(std::move(target));
        }
        const std::size_t bidx = mesh.blend_shapes.size() - 1;
        const std::size_t count = std::min(expr.vertices.size(), expr.offsets.size());
        for (std::size_t i = 0; i < count; ++i) {
            const std::uint32_t v = expr.vertices[i];
            for (std::size_t s = 0; s < mesh.surfaces.size(); ++s) {
                const std::size_t start = surf_starts[s];
                const std::size_t end = start + mesh.surfaces[s].vertices.size();
                if (v >= start && v < end) {
                    mesh.surfaces[s].blend_shapes[bidx].positions[v - start] = {
                        to_float(expr.offsets[i].x), to_float(expr.offsets[i].y),
                        to_float(expr.offsets[i].z)};
                    break;
                }
            }
        }
    }
    mesh.blend_weights.assign(mesh.blend_shapes.size(), 0.0F);

    if (!mesh.surfaces.empty() && !out.model.materials.empty()) {
        const ModelSurface& skin_surf = mesh.surfaces[0];
        const int mat_idx =
            (skin_surf.material >= 0 &&
             static_cast<std::size_t>(skin_surf.material) < out.model.materials.size())
                ? skin_surf.material
                : 0;
        ModelMaterial& skin_mat = out.model.materials[static_cast<std::size_t>(mat_idx)];
        skin_mat.standard.look = "skin";
        skin_mat.standard.subsurface_enabled = true;
        skin_mat.standard.subsurface_strength = 1.0F;
        skin_mat.standard.subsurface_skin_mode = true;
        skin_mat.standard.subsurface_transmittance_enabled = true;
        skin_mat.standard.metallic = 0.0F;
        skin_mat.standard.roughness = 1.0F;
        skin_mat.standard.metallic_texture_channel = "blue";
        skin_mat.standard.roughness_texture_channel = "green";
        skin_mat.standard.skin_roughness_2 = 0.62F;
        skin_mat.standard.skin_lobe_mix = 0.85F;
        skin_mat.standard.scatter_distance_mm = 3.6F;

        const auto load_map_image = [&](const std::string& path,
                                        std::string_view slot) -> Result<int> {
            if (path.empty()) {
                return -1;
            }
            if (!read) {
                return make_error(ErrorCode::InvalidArgument, "face map \"" + std::string(slot) +
                                                                  "\" (" + quoted(path) +
                                                                  ") requires a file reader");
            }
            auto bytes = read(path);
            if (!bytes) {
                return make_error(bytes.error().code, "face map \"" + std::string(slot) + "\" (" +
                                                          quoted(path) +
                                                          "): " + bytes.error().message);
            }
            auto decoded = render::decode_image(bytes.value());
            if (!decoded) {
                return make_error(decoded.error().code, "face map \"" + std::string(slot) + "\" (" +
                                                            quoted(path) +
                                                            "): " + decoded.error().message);
            }
            const auto idx = static_cast<int>(out.model.images.size());
            out.model.images.push_back(ModelImage{.path = {}, .image = std::move(decoded).value()});
            return idx;
        };

        auto fitted_albedo_res = load_map_image(face.maps.albedo, "albedo");
        if (!fitted_albedo_res) {
            return fitted_albedo_res.error();
        }
        auto fitted_normal_res = load_map_image(face.maps.normal, "normal");
        if (!fitted_normal_res) {
            return fitted_normal_res.error();
        }
        auto fitted_rough_res = load_map_image(face.maps.roughness, "roughness");
        if (!fitted_rough_res) {
            return fitted_rough_res.error();
        }
        auto fitted_scatter_res = load_map_image(face.maps.scatter, "scatter");
        if (!fitted_scatter_res) {
            return fitted_scatter_res.error();
        }
        auto fitted_cavity_res = load_map_image(face.maps.cavity, "cavity");
        if (!fitted_cavity_res) {
            return fitted_cavity_res.error();
        }
        const int fitted_albedo = fitted_albedo_res.value();
        const int fitted_normal = fitted_normal_res.value();
        const int fitted_rough = fitted_rough_res.value();
        const int fitted_scatter = fitted_scatter_res.value();
        const int fitted_cavity = fitted_cavity_res.value();

        const bool need_painted = fitted_albedo < 0 || fitted_normal < 0 || fitted_rough < 0 ||
                                  fitted_scatter < 0 || fitted_cavity < 0;
        if (need_painted && !skin_surf.vertices.empty()) {
            int paint_res = base.stand_in ? 512 : 2048;
            if (face.skin.resolution > 0U) {
                paint_res = static_cast<int>(face.skin.resolution);
            }
            const SkinStatistics* target_stats =
                (loaded_space && loaded_space->skin) ? &(*loaded_space->skin) : nullptr;
            static jobs::Pool skin_pool(4);
            auto painted = painted_face_maps(base, out, face, paint_res, &skin_pool, target_stats);
            if (!painted) {
                return painted.error();
            }
            auto add_img = [&](render::Image&& img) -> int {
                const auto idx = static_cast<int>(out.model.images.size());
                out.model.images.push_back(ModelImage{.path = {}, .image = std::move(img)});
                return idx;
            };
            skin_mat.albedo_image =
                fitted_albedo >= 0 ? fitted_albedo : add_img(std::move(painted.value().albedo));
            skin_mat.normal_image =
                fitted_normal >= 0 ? fitted_normal : add_img(std::move(painted.value().normal));
            skin_mat.standard.normal_enabled = skin_mat.normal_image >= 0;
            const int r_idx =
                fitted_rough >= 0 ? fitted_rough : add_img(std::move(painted.value().roughness));
            skin_mat.roughness_image = r_idx;
            if (skin_mat.metallic_image < 0) {
                skin_mat.metallic_image = r_idx;
            }
            skin_mat.cavity_image =
                fitted_cavity >= 0 ? fitted_cavity : add_img(std::move(painted.value().cavity));
            skin_mat.scatter_image =
                fitted_scatter >= 0 ? fitted_scatter : add_img(std::move(painted.value().scatter));
            skin_mat.standard.scatter_distance_mm = fitted_scatter >= 0 ? 3.6F : (3.6F * 1.3F);
        } else {
            if (fitted_albedo >= 0) {
                skin_mat.albedo_image = fitted_albedo;
            }
            if (fitted_normal >= 0) {
                skin_mat.normal_image = fitted_normal;
                skin_mat.standard.normal_enabled = true;
            }
            if (fitted_rough >= 0) {
                skin_mat.roughness_image = fitted_rough;
                if (skin_mat.metallic_image < 0) {
                    skin_mat.metallic_image = fitted_rough;
                }
            }
            if (fitted_cavity >= 0) {
                skin_mat.cavity_image = fitted_cavity;
            }
            if (fitted_scatter >= 0) {
                skin_mat.scatter_image = fitted_scatter;
                skin_mat.standard.scatter_distance_mm = 3.6F;
            }
        }

        const auto blit_eye_half = [](render::Image& atlas, const render::Image& src, int x_off) {
            if (src.width == 0U || src.height == 0U ||
                src.pixels.size() < std::size_t{src.width} * src.height * 4U) {
                return;
            }
            const int half = static_cast<int>(atlas.height);
            for (int y = 0; y < half; ++y) {
                const float fy = (static_cast<float>(y) + 0.5F) * static_cast<float>(src.height) /
                                     static_cast<float>(half) -
                                 0.5F;
                const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0,
                                          static_cast<int>(src.height) - 1);
                const int y1 = std::min(y0 + 1, static_cast<int>(src.height) - 1);
                const float ty = std::clamp(fy - static_cast<float>(y0), 0.0F, 1.0F);
                for (int x = 0; x < half; ++x) {
                    const float fx = (static_cast<float>(x) + 0.5F) *
                                         static_cast<float>(src.width) / static_cast<float>(half) -
                                     0.5F;
                    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0,
                                              static_cast<int>(src.width) - 1);
                    const int x1 = std::min(x0 + 1, static_cast<int>(src.width) - 1);
                    const float tx = std::clamp(fx - static_cast<float>(x0), 0.0F, 1.0F);
                    const auto sample = [&](int sx, int sy, int c) -> float {
                        const std::size_t idx = ((static_cast<std::size_t>(sy) * src.width) +
                                                 static_cast<std::size_t>(sx)) *
                                                    4U +
                                                static_cast<std::size_t>(c);
                        return static_cast<float>(src.pixels[idx]);
                    };
                    const std::size_t dst_idx = ((static_cast<std::size_t>(y) * atlas.width) +
                                                 static_cast<std::size_t>(x_off + x)) *
                                                4U;
                    for (int c = 0; c < 4; ++c) {
                        const float c00 = sample(x0, y0, c);
                        const float c10 = sample(x1, y0, c);
                        const float c01 = sample(x0, y1, c);
                        const float c11 = sample(x1, y1, c);
                        const float v = ((c00 * (1.0F - tx)) + (c10 * tx)) * (1.0F - ty) +
                                        ((c01 * (1.0F - tx)) + (c11 * tx)) * ty;
                        const float safe_v = std::isfinite(v) ? v : 0.0F;
                        atlas.pixels[dst_idx + static_cast<std::size_t>(c)] =
                            static_cast<std::uint8_t>(std::clamp(std::lround(safe_v), 0L, 255L));
                    }
                }
            }
        };

        static jobs::Pool eye_pool(4);
        render::Image eye_atlas = world::paint_eye(face, 512, face.seed, &eye_pool);
        if (!face.iris.sclera_texture.empty() && read) {
            if (auto bytes = read(face.iris.sclera_texture); bytes) {
                if (auto decoded = render::decode_image(bytes.value()); decoded) {
                    blit_eye_half(eye_atlas, decoded.value(), 0);
                }
            }
        }
        if (!face.iris.texture.empty() && read) {
            if (auto bytes = read(face.iris.texture); bytes) {
                if (auto decoded = render::decode_image(bytes.value()); decoded) {
                    blit_eye_half(eye_atlas, decoded.value(), static_cast<int>(eye_atlas.height));
                }
            }
        }
        const auto eye_atlas_idx = static_cast<int>(out.model.images.size());
        out.model.images.push_back(ModelImage{.path = {}, .image = std::move(eye_atlas)});

        float eye_radius_mm = 12.0F;
        if (mesh.surfaces.size() > 1U && !mesh.surfaces[1].vertices.empty()) {
            float min_x = std::numeric_limits<float>::infinity();
            float max_x = -std::numeric_limits<float>::infinity();
            for (const render::Vertex3D& v : mesh.surfaces[1].vertices) {
                min_x = std::min(min_x, v.position[0]);
                max_x = std::max(max_x, v.position[0]);
            }
            const float r_est = 0.5F * (max_x - min_x) * 1000.0F;
            if (r_est > 2.0F && r_est < 30.0F) {
                eye_radius_mm = r_est;
            }
        }
        const float eye_scale = eye_radius_mm / 12.0F;
        const float pupil_init = std::clamp(face.iris.pupil, 0.05F, 0.95F);

        const auto configure_surface_mat = [&](std::size_t surf_idx, auto&& fn) {
            if (surf_idx >= mesh.surfaces.size()) {
                return;
            }
            const int midx = mesh.surfaces[surf_idx].material;
            if (midx < 0 || static_cast<std::size_t>(midx) >= out.model.materials.size()) {
                return;
            }
            fn(out.model.materials[static_cast<std::size_t>(midx)]);
        };

        for (const std::size_t sidx : {std::size_t{1}, std::size_t{2}}) {
            configure_surface_mat(sidx, [&](ModelMaterial& mat) {
                mat.standard.look = "eye";
                mat.standard.albedo_color = {1.0F, 1.0F, 1.0F, 1.0F};
                mat.standard.metallic = 0.0F;
                mat.standard.roughness = 0.02F;
                mat.standard.eye_ior = 1.376F;
                mat.standard.eye_iris_radius_mm = 6.0F * eye_scale;
                mat.standard.eye_iris_depth_mm = 2.5F * eye_scale;
                mat.standard.eye_pupil = pupil_init;
                mat.standard.eye_limbus_mm = 0.5F * eye_scale;
                mat.standard.eye_radius_mm = eye_radius_mm;
                mat.albedo_image = eye_atlas_idx;
            });
        }
        for (const std::size_t sidx : {std::size_t{11}, std::size_t{12}}) {
            configure_surface_mat(sidx, [&](ModelMaterial& mat) {
                mat.standard.look = "eye";
                mat.standard.albedo_color = {1.0F, 1.0F, 1.0F, 1.0F};
                mat.standard.metallic = 0.0F;
                mat.standard.roughness = 0.95F;
                mat.standard.eye_ior = 1.0F;
                mat.standard.eye_iris_radius_mm = 6.0F * eye_scale;
                mat.standard.eye_iris_depth_mm = 2.5F * eye_scale;
                mat.standard.eye_pupil = pupil_init;
                mat.standard.eye_limbus_mm = 0.5F * eye_scale;
                mat.standard.eye_radius_mm = eye_radius_mm;
                mat.albedo_image = eye_atlas_idx;
            });
        }
        for (const std::size_t sidx : {std::size_t{3}, std::size_t{4}}) {
            configure_surface_mat(sidx, [&](ModelMaterial& mat) {
                mat.standard.look = "enamel";
                mat.standard.metallic = 0.0F;
                mat.standard.roughness = 0.22F;
                mat.standard.scatter_distance_mm = 0.6F;
                mat.standard.subsurface_enabled = true;
                mat.standard.subsurface_strength = 1.0F;
                mat.standard.subsurface_skin_mode = false;
                mat.standard.subsurface_transmittance_enabled = true;
                mat.standard.subsurface_transmittance_depth = 0.02F;
                mat.standard.subsurface_transmittance_color = {0.96F, 0.94F, 0.88F, 1.0F};
            });
        }
        for (const std::size_t sidx : {std::size_t{5}, std::size_t{6}}) {
            configure_surface_mat(sidx, [&](ModelMaterial& mat) {
                mat.standard.look = "skin";
                mat.standard.vertex_color_use_as_albedo = true;
                mat.standard.metallic = 0.0F;
                mat.standard.roughness = 0.22F;
                mat.standard.skin_roughness_2 = 0.4F;
                mat.standard.skin_lobe_mix = 0.85F;
                mat.standard.scatter_distance_mm = 1.5F;
                mat.standard.subsurface_enabled = true;
                mat.standard.subsurface_strength = 1.0F;
                mat.standard.subsurface_skin_mode = true;
                mat.standard.subsurface_transmittance_enabled = true;
            });
        }
        configure_surface_mat(7, [&](ModelMaterial& mat) {
            mat.standard.vertex_color_use_as_albedo = true;
            mat.standard.cull_mode = "disabled";
        });
    }

    out.measures = measure_face(base, out.rest);
    return out;
}

void apply_eye_shape_weights(std::string_view material_name,
                             const std::map<std::string, float>& shape_weights,
                             render::Material3D& material) {
    if (material.look != render::SurfaceLook::Eye || shape_weights.empty()) {
        return;
    }
    const bool is_left = material_name.find("left") != std::string_view::npos;
    const bool is_right = material_name.find("right") != std::string_view::npos;
    std::string_view shape_name;
    if (is_left && !is_right) {
        shape_name = "pupilDilateLeft";
    } else if (is_right && !is_left) {
        shape_name = "pupilDilateRight";
    } else {
        return;
    }
    const auto it = shape_weights.find(std::string(shape_name));
    if (it == shape_weights.end()) {
        return;
    }
    const float w = std::clamp(it->second, 0.0F, 1.0F);
    if (w > 0.0F) {
        const float base_pupil = std::clamp(material.eye.pupil, 0.05F, 0.95F);
        const float target = std::max(base_pupil, 0.75F);
        material.eye.pupil = base_pupil + ((target - base_pupil) * w);
    }
}

std::string baked_head_path(std::string_view recipe_path) {
    if (recipe_path.ends_with(world::kCharacterSuffix)) {
        std::string out(recipe_path.substr(0, recipe_path.size() - world::kCharacterSuffix.size()));
        out += ".head.glb";
        return out;
    }
    if (recipe_path.ends_with(world::kFaceSuffix)) {
        std::string out(recipe_path.substr(0, recipe_path.size() - world::kFaceSuffix.size()));
        out += ".head.glb";
        return out;
    }
    std::string out(recipe_path);
    out += ".head.glb";
    return out;
}

Result<StandardHead> resolve_standard_head(const world::CharacterFace& face,
                                           const ModelReader& read) {
    if (!face.baked.empty()) {
        if (!read) {
            return make_error(ErrorCode::InvalidArgument,
                              "a file reader is needed to load baked head \"" + face.baked + "\"");
        }
        auto bytes = read(face.baked);
        if (!bytes) {
            return bytes.error();
        }
        auto loaded = load_model(bytes.value(), face.baked, read);
        if (!loaded) {
            return loaded.error();
        }
        if (loaded.value().meshes.empty() || loaded.value().meshes[0].surfaces.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "baked head \"" + face.baked + "\" contains no mesh");
        }
        StandardHead out;
        out.model = std::move(loaded).value();
        out.baked = true;
        for (const ModelSurface& surf : out.model.meshes[0].surfaces) {
            for (const render::Vertex3D& v : surf.vertices) {
                out.rest.push_back({static_cast<real_t>(v.position[0]),
                                    static_cast<real_t>(v.position[1]),
                                    static_cast<real_t>(v.position[2])});
            }
        }
        return out;
    }
    const bool force_stand_in = platform::environment_variable("SLASH_FACE_DATA") == "stand_in";
    auto base = face_base(force_stand_in);
    if (!base) {
        return base.error();
    }
    return build_standard_head(*base.value(), face, read);
}

Vec3 standard_head_collar_center(const StandardHead& head) {
    if (head.model.meshes.empty() || head.model.meshes[0].surfaces.empty()) {
        return {};
    }
    const ModelSurface& skin = head.model.meshes[0].surfaces[0];
    if (skin.vertices.empty()) {
        return {};
    }

    using Key = std::array<std::int64_t, 3>;
    std::map<Key, std::size_t> key_to_weld;
    std::vector<Vec3> weld_pos;
    std::vector<std::size_t> vert_to_weld(skin.vertices.size(), 0);
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        const auto& p = skin.vertices[i].position;
        const Key k = {std::llround(static_cast<double>(p[0]) * 10000.0),
                       std::llround(static_cast<double>(p[1]) * 10000.0),
                       std::llround(static_cast<double>(p[2]) * 10000.0)};
        const auto [it, inserted] = key_to_weld.emplace(k, weld_pos.size());
        if (inserted) {
            weld_pos.push_back(
                {static_cast<real_t>(p[0]), static_cast<real_t>(p[1]), static_cast<real_t>(p[2])});
        }
        vert_to_weld[i] = it->second;
    }

    std::map<std::pair<std::size_t, std::size_t>, int> edge_counts;
    for (std::size_t t = 0; t + 2 < skin.indices.size(); t += 3) {
        const std::array<std::size_t, 3> tri = {
            vert_to_weld[skin.indices[t]],
            vert_to_weld[skin.indices[t + 1]],
            vert_to_weld[skin.indices[t + 2]],
        };
        if (tri[0] == tri[1] || tri[1] == tri[2] || tri[2] == tri[0]) {
            continue;
        }
        for (int e = 0; e < 3; ++e) {
            ++edge_counts[{tri[static_cast<std::size_t>(e)],
                           tri[static_cast<std::size_t>((e + 1) % 3)]}];
        }
    }
    std::map<std::size_t, std::vector<std::size_t>> boundary_next;
    for (const auto& [edge, count] : edge_counts) {
        if (count == 1 && !edge_counts.contains({edge.second, edge.first})) {
            boundary_next[edge.first].push_back(edge.second);
        }
    }

    std::set<std::pair<std::size_t, std::size_t>> visited;
    std::optional<Vec3> best_loop_center;
    double best_avg_y = std::numeric_limits<double>::infinity();
    for (const auto& [start, nexts] : boundary_next) {
        for (const std::size_t first_next : nexts) {
            if (visited.contains({start, first_next})) {
                continue;
            }
            std::vector<std::size_t> loop;
            std::size_t curr = start;
            std::size_t nxt = first_next;
            std::set<std::size_t> in_loop;
            bool closed = false;
            for (std::size_t step = 0; step <= boundary_next.size() + 2; ++step) {
                visited.insert({curr, nxt});
                loop.push_back(curr);
                in_loop.insert(curr);
                if (nxt == start) {
                    closed = true;
                    break;
                }
                if (in_loop.contains(nxt)) {
                    break;
                }
                const auto it = boundary_next.find(nxt);
                if (it == boundary_next.end() || it->second.empty()) {
                    break;
                }
                std::size_t chosen = it->second.front();
                for (const std::size_t cand : it->second) {
                    if (!visited.contains({nxt, cand})) {
                        chosen = cand;
                        break;
                    }
                }
                curr = nxt;
                nxt = chosen;
            }
            if (!closed || loop.size() < 8) {
                continue;
            }
            double cx = 0.0;
            double cy = 0.0;
            double cz = 0.0;
            for (const std::size_t w : loop) {
                cx += static_cast<double>(weld_pos[w].x);
                cy += static_cast<double>(weld_pos[w].y);
                cz += static_cast<double>(weld_pos[w].z);
            }
            const double inv = 1.0 / static_cast<double>(loop.size());
            cx *= inv;
            cy *= inv;
            cz *= inv;
            unsigned quads = 0;
            for (const std::size_t w : loop) {
                const double dx = static_cast<double>(weld_pos[w].x) - cx;
                const double dz = static_cast<double>(weld_pos[w].z) - cz;
                const unsigned q = (dx >= 0.0 ? 0U : 1U) | (dz >= 0.0 ? 0U : 2U);
                quads |= (1U << q);
            }
            if (quads == 0xFU && cy < best_avg_y) {
                best_avg_y = cy;
                best_loop_center =
                    Vec3{static_cast<real_t>(cx), static_cast<real_t>(cy), static_cast<real_t>(cz)};
            }
        }
    }
    if (best_loop_center) {
        return *best_loop_center;
    }

    float min_y = std::numeric_limits<float>::infinity();
    for (const render::Vertex3D& v : skin.vertices) {
        min_y = std::min(min_y, v.position[1]);
    }
    const float collar_band = min_y + 0.012F;
    double cx_sum = 0.0;
    double cz_sum = 0.0;
    std::size_t collar_count = 0;
    for (const render::Vertex3D& v : skin.vertices) {
        if (v.position[1] <= collar_band) {
            cx_sum += static_cast<double>(v.position[0]);
            cz_sum += static_cast<double>(v.position[2]);
            ++collar_count;
        }
    }
    const double cx = collar_count > 0 ? cx_sum / static_cast<double>(collar_count) : 0.0;
    const double cz = collar_count > 0 ? cz_sum / static_cast<double>(collar_count) : 0.0;
    return {static_cast<real_t>(cx), static_cast<real_t>(min_y), static_cast<real_t>(cz)};
}

world::StandardHeadInfo standard_head_info(const StandardHead& head) {
    world::StandardHeadInfo info;
    if (head.model.meshes.empty() || head.model.meshes[0].surfaces.empty()) {
        return info;
    }
    const ModelSurface& skin = head.model.meshes[0].surfaces[0];
    if (skin.vertices.empty()) {
        return info;
    }
    float min_x = std::numeric_limits<float>::infinity();
    float max_x = -std::numeric_limits<float>::infinity();
    float min_y = std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    float min_z = std::numeric_limits<float>::infinity();
    float max_z = -std::numeric_limits<float>::infinity();
    for (const render::Vertex3D& v : skin.vertices) {
        min_x = std::min(min_x, v.position[0]);
        max_x = std::max(max_x, v.position[0]);
        min_y = std::min(min_y, v.position[1]);
        max_y = std::max(max_y, v.position[1]);
        min_z = std::min(min_z, v.position[2]);
        max_z = std::max(max_z, v.position[2]);
    }
    const Vec3 collar = standard_head_collar_center(head);

    float chin_y = min_y + (0.22F * (max_y - min_y));
    float mouth_y = min_y + (0.36F * (max_y - min_y));
    float nose_y = min_y + (0.52F * (max_y - min_y));
    float nose_z = max_z;
    if (const auto chin_i = landmark_index_by_name("jaw_08");
        chin_i && *chin_i < head.landmarks.size() &&
        head.landmarks[*chin_i] < skin.vertices.size()) {
        chin_y = skin.vertices[head.landmarks[*chin_i]].position[1];
    }
    if (const auto lip_i = landmark_index_by_name("lip_outer_3");
        lip_i && *lip_i < head.landmarks.size() && head.landmarks[*lip_i] < skin.vertices.size()) {
        mouth_y = skin.vertices[head.landmarks[*lip_i]].position[1];
    }
    const auto nose_tip_i = landmark_index_by_name("nose_bridge_3");
    if (nose_tip_i && *nose_tip_i < head.landmarks.size() &&
        head.landmarks[*nose_tip_i] < skin.vertices.size()) {
        nose_y = skin.vertices[head.landmarks[*nose_tip_i]].position[1];
        nose_z = skin.vertices[head.landmarks[*nose_tip_i]].position[2];
    } else if (const auto nose_i = landmark_index_by_name("nose_base_2");
               nose_i && *nose_i < head.landmarks.size() &&
               head.landmarks[*nose_i] < skin.vertices.size()) {
        nose_y = skin.vertices[head.landmarks[*nose_i]].position[1];
        nose_z = skin.vertices[head.landmarks[*nose_i]].position[2];
    }

    const auto collar_y = static_cast<float>(collar.y);
    float head_base_y = std::max(collar_y + 0.025F, chin_y - 0.005F);
    if (head_base_y >= max_y - 0.05F) {
        head_base_y = collar_y + (0.15F * (max_y - collar_y));
    }
    info.neck_length = std::max(0.03F, head_base_y - collar_y);

    double best_neck_r = std::numeric_limits<double>::infinity();
    const float neck_lo_y = std::max(min_y, collar_y - 0.01F);
    const float neck_hi_y = std::max(neck_lo_y + 0.01F, chin_y - 0.005F);
    constexpr int kNeckSlices = 16;
    for (int s = 0; s < kNeckSlices; ++s) {
        const float t = static_cast<float>(s) / static_cast<float>(std::max(1, kNeckSlices - 1));
        const float sy = neck_lo_y + (t * (neck_hi_y - neck_lo_y));
        double sx = 0.0;
        double sz = 0.0;
        std::size_t cnt = 0;
        for (const render::Vertex3D& v : skin.vertices) {
            if (std::abs(v.position[1] - sy) <= 0.008F) {
                sx += static_cast<double>(v.position[0]);
                sz += static_cast<double>(v.position[2]);
                ++cnt;
            }
        }
        if (cnt < 8) {
            continue;
        }
        sx /= static_cast<double>(cnt);
        sz /= static_cast<double>(cnt);
        double rad_sum = 0.0;
        for (const render::Vertex3D& v : skin.vertices) {
            if (std::abs(v.position[1] - sy) <= 0.008F) {
                const double dx = static_cast<double>(v.position[0]) - sx;
                const double dz = static_cast<double>(v.position[2]) - sz;
                rad_sum += std::sqrt((dx * dx) + (dz * dz));
            }
        }
        const double mean_r = rad_sum / static_cast<double>(cnt);
        if (mean_r >= 0.015) {
            best_neck_r = std::min(best_neck_r, mean_r);
        }
    }
    if (std::isfinite(best_neck_r)) {
        info.neck_radius = static_cast<float>(std::clamp(best_neck_r, 0.02, 0.09));
    } else {
        info.neck_radius = 0.055F;
    }

    float h_min_x = std::numeric_limits<float>::infinity();
    float h_max_x = -std::numeric_limits<float>::infinity();
    float h_min_z = std::numeric_limits<float>::infinity();
    float h_max_z = -std::numeric_limits<float>::infinity();
    for (const render::Vertex3D& v : skin.vertices) {
        if (v.position[1] >= head_base_y - 0.005F) {
            h_min_x = std::min(h_min_x, v.position[0]);
            h_max_x = std::max(h_max_x, v.position[0]);
            h_min_z = std::min(h_min_z, v.position[2]);
            h_max_z = std::max(h_max_z, v.position[2]);
        }
    }
    if (!std::isfinite(h_min_x)) {
        h_min_x = min_x;
        h_max_x = max_x;
        h_min_z = min_z;
        h_max_z = max_z;
    }
    info.width = h_max_x - h_min_x;
    info.height = max_y - head_base_y;
    info.depth = h_max_z - h_min_z;

    const float cx = 0.5F * (h_min_x + h_max_x);
    const float cy = head_base_y + (0.5F * info.height);
    const float cz = 0.5F * (h_min_z + h_max_z);

    constexpr std::size_t kSlices = 32;
    const float step_y = info.height / static_cast<float>(kSlices - 1);
    const float half_slab = std::max(step_y * 0.52F, 0.004F);
    std::vector<Vec2> front_prof;
    std::vector<Vec2> back_prof;
    std::vector<Vec2> left_front;
    std::vector<Vec2> right_front;
    front_prof.reserve(kSlices);
    back_prof.reserve(kSlices);
    left_front.reserve(kSlices);
    right_front.reserve(kSlices);

    std::size_t best_mouth = kSlices / 3;
    float best_mouth_dy = std::numeric_limits<float>::infinity();
    std::size_t best_nose = kSlices / 2;
    float best_nose_dy = std::numeric_limits<float>::infinity();
    for (std::size_t s = 0; s < kSlices; ++s) {
        const float y = head_base_y + (static_cast<float>(s) * step_y);
        float fz = -std::numeric_limits<float>::infinity();
        float bz = std::numeric_limits<float>::infinity();
        float lx = -std::numeric_limits<float>::infinity();
        float rx = std::numeric_limits<float>::infinity();
        for (const render::Vertex3D& v : skin.vertices) {
            if (std::abs(v.position[1] - y) <= half_slab) {
                if (std::abs(v.position[0] - cx) <= 0.025F) {
                    fz = std::max(fz, v.position[2]);
                }
                bz = std::min(bz, v.position[2]);
                lx = std::max(lx, v.position[0]);
                rx = std::min(rx, v.position[0]);
            }
        }
        if (!std::isfinite(fz)) {
            fz = cz;
        }
        if (!std::isfinite(bz)) {
            bz = cz;
        }
        if (!std::isfinite(lx)) {
            lx = cx;
        }
        if (!std::isfinite(rx)) {
            rx = cx;
        }
        front_prof.push_back({static_cast<real_t>(fz - cz), static_cast<real_t>(y - cy)});
        back_prof.push_back({static_cast<real_t>(bz - cz), static_cast<real_t>(y - cy)});
        left_front.push_back({static_cast<real_t>(lx - cx), static_cast<real_t>(y - cy)});
        right_front.push_back({static_cast<real_t>(rx - cx), static_cast<real_t>(y - cy)});
        if (s > 0 && s + 1 < kSlices) {
            if (const float dy = std::abs(y - mouth_y); dy < best_mouth_dy) {
                best_mouth_dy = dy;
                best_mouth = s;
            }
            if (const float dy = std::abs(y - nose_y); dy < best_nose_dy) {
                best_nose_dy = dy;
                best_nose = s;
            }
        }
    }
    if (best_nose < front_prof.size()) {
        front_prof[best_nose].x =
            std::max(front_prof[best_nose].x, static_cast<real_t>(nose_z - cz));
    }
    info.profile.points = front_prof;
    info.profile.front_count = front_prof.size();
    info.profile.mouth_index = best_mouth;
    for (std::size_t s = kSlices - 1; s-- > 1;) {
        info.profile.points.push_back(back_prof[s]);
    }
    Vec3 eye_sum{};
    float eye_min_y = std::numeric_limits<float>::infinity();
    float eye_max_y = -std::numeric_limits<float>::infinity();
    std::size_t eye_cnt = 0;
    if (head.model.meshes[0].surfaces.size() > 1) {
        for (const render::Vertex3D& v : head.model.meshes[0].surfaces[1].vertices) {
            eye_sum.x += static_cast<real_t>(v.position[0]);
            eye_sum.y += static_cast<real_t>(v.position[1]);
            eye_sum.z += static_cast<real_t>(v.position[2]);
            eye_min_y = std::min(eye_min_y, v.position[1]);
            eye_max_y = std::max(eye_max_y, v.position[1]);
            ++eye_cnt;
        }
    }
    if (eye_cnt > 0) {
        const auto inv = static_cast<real_t>(1.0 / static_cast<double>(eye_cnt));
        const real_t er =
            std::max<real_t>(static_cast<real_t>(0.5F * (eye_max_y - eye_min_y)), 0.008F);
        info.profile.eye = {(eye_sum.z * inv) - static_cast<real_t>(cz) + (er * 0.45F),
                            (eye_sum.y * inv) - static_cast<real_t>(cy)};
        info.profile.eye_radius = er * 0.7F;
    } else {
        info.profile.eye = {static_cast<real_t>(info.depth * 0.28F),
                            static_cast<real_t>(info.height * 0.08F)};
        info.profile.eye_radius = 0.0085F;
    }
    info.profile.eye_open = 1.0F;
    info.profile.brow = {info.profile.eye.x, info.profile.eye.y + (info.profile.eye_radius * 2.2F)};
    if (const auto brow_i = landmark_index_by_name("brow_l_2");
        brow_i && *brow_i < head.landmarks.size() &&
        head.landmarks[*brow_i] < skin.vertices.size()) {
        const auto& bp = skin.vertices[head.landmarks[*brow_i]].position;
        info.profile.brow = {static_cast<real_t>(bp[2] - cz), static_cast<real_t>(bp[1] - cy)};
    }
    info.profile.ear = {0.0F, 0.0F};
    if (const auto ear_i = landmark_index_by_name("tragus_l");
        ear_i && *ear_i < head.landmarks.size() && head.landmarks[*ear_i] < skin.vertices.size()) {
        const auto& ep = skin.vertices[head.landmarks[*ear_i]].position;
        info.profile.ear = {static_cast<real_t>(ep[2] - cz), static_cast<real_t>(ep[1] - cy)};
    }

    info.front_outline = std::move(left_front);
    for (std::size_t s = kSlices; s-- > 0;) {
        info.front_outline.push_back(right_front[s]);
    }
    return info;
}

Model exportable_head_model(const StandardHead& head) {
    Model out = head.model;
    if (out.meshes.empty() || out.meshes[0].surfaces.empty()) {
        return out;
    }
    const bool has_valid_part =
        !out.parts.empty() && out.parts[0].node_index >= 0 &&
        static_cast<std::size_t>(out.parts[0].node_index) < out.nodes.size();
    if (has_valid_part && !out.skins.empty()) {
        return out;
    }
    const ModelSurface& skin = out.meshes[0].surfaces[0];
    float min_y = std::numeric_limits<float>::infinity();
    float max_y = -std::numeric_limits<float>::infinity();
    for (const render::Vertex3D& v : skin.vertices) {
        min_y = std::min(min_y, v.position[1]);
        max_y = std::max(max_y, v.position[1]);
    }
    if (!std::isfinite(min_y)) {
        min_y = -0.1F;
        max_y = 0.1F;
    }
    const auto centroid = [](const ModelSurface& surf, Vec3 fallback) {
        if (surf.vertices.empty()) {
            return fallback;
        }
        double sx = 0.0;
        double sy = 0.0;
        double sz = 0.0;
        for (const render::Vertex3D& v : surf.vertices) {
            sx += static_cast<double>(v.position[0]);
            sy += static_cast<double>(v.position[1]);
            sz += static_cast<double>(v.position[2]);
        }
        const double inv = 1.0 / static_cast<double>(surf.vertices.size());
        return Vec3{static_cast<real_t>(sx * inv), static_cast<real_t>(sy * inv),
                    static_cast<real_t>(sz * inv)};
    };
    const Vec3 eye_l = out.meshes[0].surfaces.size() > 1
                           ? centroid(out.meshes[0].surfaces[1], {0.032F, 0.02F, 0.08F})
                           : Vec3{0.032F, 0.02F, 0.08F};
    const Vec3 eye_r = out.meshes[0].surfaces.size() > 2
                           ? centroid(out.meshes[0].surfaces[2], {-0.032F, 0.02F, 0.08F})
                           : Vec3{-0.032F, 0.02F, 0.08F};
    Vec3 tragus_mid{0.0F, min_y + (0.45F * (max_y - min_y)), 0.0F};
    const auto tl = landmark_index_by_name("tragus_l");
    const auto tr = landmark_index_by_name("tragus_r");
    if (tl && tr && *tl < head.landmarks.size() && *tr < head.landmarks.size() &&
        head.landmarks[*tl] < skin.vertices.size() && head.landmarks[*tr] < skin.vertices.size()) {
        const auto& pl = skin.vertices[head.landmarks[*tl]].position;
        const auto& pr = skin.vertices[head.landmarks[*tr]].position;
        tragus_mid = {static_cast<real_t>(0.5F * (pl[0] + pr[0])),
                      static_cast<real_t>(0.5F * (pl[1] + pr[1])),
                      static_cast<real_t>(0.5F * (pl[2] + pr[2]))};
    }
    const std::array<Vec3, 5> world_pos = {
        Vec3{0.0F, min_y, 0.0F},
        Vec3{tragus_mid.x, tragus_mid.y - 0.025F, tragus_mid.z},
        tragus_mid,
        eye_l,
        eye_r,
    };
    constexpr std::array<std::string_view, 5> kBones = {"Neck", "Head", "Jaw", "LeftEye",
                                                        "RightEye"};
    constexpr std::array<int, 5> kParents = {-1, 0, 1, 1, 1};
    out.nodes.clear();
    for (std::size_t b = 0; b < kBones.size(); ++b) {
        ModelNode node;
        node.name = std::string(kBones[b]);
        node.parent = kParents[b];
        node.position = kParents[b] >= 0
                            ? (world_pos[b] - world_pos[static_cast<std::size_t>(kParents[b])])
                            : world_pos[b];
        node.file_index = static_cast<int>(b);
        out.nodes.push_back(std::move(node));
    }
    ModelNode mesh_node;
    mesh_node.name = "head";
    mesh_node.parent = -1;
    mesh_node.file_index = static_cast<int>(out.nodes.size());
    const int head_node_index = mesh_node.file_index;
    out.nodes.push_back(std::move(mesh_node));

    out.parts.clear();
    out.parts.push_back(
        {.node = "head", .mesh = 0, .transform = {}, .node_index = head_node_index, .skin = 0});

    out.skins.clear();
    ModelSkin skin_def;
    skin_def.name = "head_skin";
    skin_def.joints = {0, 1, 2, 3, 4};
    skin_def.inverse_binds.resize(5);
    for (std::size_t b = 0; b < 5; ++b) {
        world::Affine3D ib{};
        ib.origin = world_pos[b] * -1.0F;
        skin_def.inverse_binds[b] = ib;
    }
    out.skins.push_back(std::move(skin_def));

    for (std::size_t s = 0; s < out.meshes[0].surfaces.size(); ++s) {
        ModelSurface& surf = out.meshes[0].surfaces[s];
        if (surf.weights.size() == surf.vertices.size()) {
            continue;
        }
        surf.weights.clear();
        surf.weights.reserve(surf.vertices.size());
        std::uint16_t joint = 1;
        if (s == 1 || s == 11) {
            joint = 3;
        } else if (s == 2 || s == 12) {
            joint = 4;
        } else if (s == 4 || s == 6) {
            joint = 2;
        }
        for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
            VertexWeights w{};
            w.joints[0] = joint;
            w.weights[0] = 1.0F;
            surf.weights.push_back(w);
        }
    }
    return out;
}

void install_standard_head_source() {
    world::set_standard_head_source(
        [](const world::CharacterFace& face,
           const world::FileReader& read) -> std::optional<world::StandardHeadInfo> {
            const ModelReader model_read =
                read ? ModelReader([&read](std::string_view p) { return read(p); }) : ModelReader{};
            auto resolved = resolve_standard_head(face, model_read);
            if (!resolved) {
                return std::nullopt;
            }
            return standard_head_info(resolved.value());
        });
}

}
