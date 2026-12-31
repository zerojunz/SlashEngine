#include "slash/scene3d/standard_head.hpp"

#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/face_sliders.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numbers>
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
    if (!face.shape_space.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "/shape_space: learned shape spaces come with face.learn");
    }
    if (base.rest.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no head mesh");
    }

    const std::size_t vcount = base.vertex_count();
    const std::size_t n_modes = base.identity.size();
    const std::vector<Vec3> base_pos = base_rest_positions(base);
    if (base_pos.size() != vcount) {
        return make_error(ErrorCode::InvalidArgument, "face base vertex count mismatch");
    }

    StandardHead out;
    out.weights.assign(n_modes, 0.0);
    for (const std::string& wmsg : face.warnings) {
        out.warnings.push_back({.pointer = "", .message = wmsg, .sigmas = 0.0});
    }

    std::vector<std::string_view> mode_names;
    mode_names.reserve(n_modes);
    for (const FaceMode& m : base.identity) {
        mode_names.push_back(m.name);
    }

    for (const auto& [name, val] : face.identity) {
        std::optional<std::size_t> found;
        for (std::size_t m = 0; m < n_modes; ++m) {
            if (base.identity[m].name == name) {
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
        const double scale = w * static_cast<double>(base.identity[m].sigma);
        const FaceMode& mode = base.identity[m];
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
                col_mm[m] = mode_delta_at(base.identity[m], v) *
                            (static_cast<double>(base.identity[m].sigma) * 1000.0);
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
            const double scale = drag_w[m] * static_cast<double>(base.identity[m].sigma);
            const FaceMode& mode = base.identity[m];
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
                const FaceMode& mode = base.identity[m];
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

    out.measures = measure_face(base, out.rest);
    return out;
}

}
