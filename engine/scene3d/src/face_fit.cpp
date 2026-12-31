#include "slash/scene3d/face_fit.hpp"

#include "slash/core/linear.hpp"
#include "slash/core/text.hpp"
#include "slash/scene3d/skeleton.hpp"
#include "slash/scene3d/surface_tree.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <queue>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::scene3d {

namespace {

struct Vec3d {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    Vec3d operator+(Vec3d o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3d operator-(Vec3d o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3d operator*(double s) const { return {x * s, y * s, z * s}; }
};

double dot3(Vec3d a, Vec3d b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

Vec3d cross3(Vec3d a, Vec3d b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

double norm3(Vec3d v) {
    return std::sqrt(dot3(v, v));
}

Vec3d normalize3(Vec3d v) {
    const double n = norm3(v);
    if (n > 1e-12) {
        return v * (1.0 / n);
    }
    return {0.0, 1.0, 0.0};
}

Vec3d to_d(Vec3 v) {
    return {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
}

Vec3 to_r(Vec3d v) {
    return {static_cast<real_t>(v.x), static_cast<real_t>(v.y), static_cast<real_t>(v.z)};
}

struct Quatd {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    double w = 1.0;
};

Quatd normalize_quat(Quatd q) {
    const double n = std::sqrt((q.x * q.x) + (q.y * q.y) + (q.z * q.z) + (q.w * q.w));
    if (n > 1e-12) {
        q.x /= n;
        q.y /= n;
        q.z /= n;
        q.w /= n;
    } else {
        q = {0.0, 0.0, 0.0, 1.0};
    }
    bool negate = false;
    if (std::abs(q.w) > 1e-12) {
        negate = q.w < 0.0;
    } else if (std::abs(q.x) > 1e-12) {
        negate = q.x < 0.0;
    } else if (std::abs(q.y) > 1e-12) {
        negate = q.y < 0.0;
    } else {
        negate = q.z < 0.0;
    }
    if (negate) {
        q.x = -q.x;
        q.y = -q.y;
        q.z = -q.z;
        q.w = -q.w;
    }
    return q;
}

Quatd to_qd(Quat q) {
    return normalize_quat({static_cast<double>(q.x), static_cast<double>(q.y),
                           static_cast<double>(q.z), static_cast<double>(q.w)});
}

Quat to_qr(Quatd q) {
    const Quatd u = normalize_quat(q);
    return {static_cast<real_t>(u.x), static_cast<real_t>(u.y), static_cast<real_t>(u.z),
            static_cast<real_t>(u.w)};
}

Quatd quat_mul(Quatd a, Quatd b) {
    return normalize_quat({
        (a.w * b.x) + (a.x * b.w) + (a.y * b.z) - (a.z * b.y),
        (a.w * b.y) - (a.x * b.z) + (a.y * b.w) + (a.z * b.x),
        (a.w * b.z) + (a.x * b.y) - (a.y * b.x) + (a.z * b.w),
        (a.w * b.w) - (a.x * b.x) - (a.y * b.y) - (a.z * b.z),
    });
}

Vec3d quat_rotate(Quatd q, Vec3d v) {
    const Vec3d qv{q.x, q.y, q.z};
    const Vec3d t = cross3(qv, v) * 2.0;
    return v + (t * q.w) + cross3(qv, t);
}

using Mat3d = std::array<std::array<double, 3>, 3>;

Mat3d mat3_mul(const Mat3d& a, const Mat3d& b) {
    Mat3d out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out[r][c] = (a[r][0] * b[0][c]) + (a[r][1] * b[1][c]) + (a[r][2] * b[2][c]);
        }
    }
    return out;
}

Mat3d mat3_transpose(const Mat3d& a) {
    Mat3d out{};
    for (std::size_t r = 0; r < 3; ++r) {
        for (std::size_t c = 0; c < 3; ++c) {
            out[r][c] = a[c][r];
        }
    }
    return out;
}

double mat3_det(const Mat3d& m) {
    return (m[0][0] * ((m[1][1] * m[2][2]) - (m[1][2] * m[2][1]))) -
           (m[0][1] * ((m[1][0] * m[2][2]) - (m[1][2] * m[2][0]))) +
           (m[0][2] * ((m[1][0] * m[2][1]) - (m[1][1] * m[2][0])));
}

Quatd mat3_to_quat(const Mat3d& m) {
    const double trace = m[0][0] + m[1][1] + m[2][2];
    Quatd q{};
    if (trace > 0.0) {
        const double s = std::sqrt(trace + 1.0) * 2.0;
        q.w = 0.25 * s;
        q.x = (m[2][1] - m[1][2]) / s;
        q.y = (m[0][2] - m[2][0]) / s;
        q.z = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        const double s = std::sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]) * 2.0;
        q.w = (m[2][1] - m[1][2]) / s;
        q.x = 0.25 * s;
        q.y = (m[0][1] + m[1][0]) / s;
        q.z = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        const double s = std::sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]) * 2.0;
        q.w = (m[0][2] - m[2][0]) / s;
        q.x = (m[0][1] + m[1][0]) / s;
        q.y = 0.25 * s;
        q.z = (m[1][2] + m[2][1]) / s;
    } else {
        const double s = std::sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]) * 2.0;
        q.w = (m[1][0] - m[0][1]) / s;
        q.x = (m[0][2] + m[2][0]) / s;
        q.y = (m[1][2] + m[2][1]) / s;
        q.z = 0.25 * s;
    }
    return normalize_quat(q);
}

Quatd exp_axis_angle(Vec3d omega) {
    const double angle = norm3(omega);
    if (angle < 1e-12) {
        return normalize_quat({0.5 * omega.x, 0.5 * omega.y, 0.5 * omega.z, 1.0});
    }
    const Vec2f cs = slash::cos_sin(static_cast<float>(0.5 * angle));
    const double s = static_cast<double>(cs.y) / angle;
    return normalize_quat({omega.x * s, omega.y * s, omega.z * s, static_cast<double>(cs.x)});
}

std::vector<Vec3> compute_vertex_normals(std::span<const Vec3> positions,
                                         std::span<const std::uint32_t> indices) {
    if (positions.empty()) {
        return {};
    }
    Vec3d lo = to_d(positions[0]);
    Vec3d hi = lo;
    for (const Vec3& p : positions) {
        const Vec3d d = to_d(p);
        lo.x = std::min(lo.x, d.x);
        lo.y = std::min(lo.y, d.y);
        lo.z = std::min(lo.z, d.z);
        hi.x = std::max(hi.x, d.x);
        hi.y = std::max(hi.y, d.y);
        hi.z = std::max(hi.z, d.z);
    }
    const double inv_weld = 1.0 / (std::max(1e-6, norm3(hi - lo)) * 1e-5);
    using WeldKey = std::array<std::int64_t, 3>;
    std::map<WeldKey, std::size_t> weld_map;
    std::vector<std::size_t> v_to_weld(positions.size(), 0);
    std::vector<Vec3d> accum;
    accum.reserve(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
        const Vec3d d = to_d(positions[i]);
        const WeldKey key = {std::llround(d.x * inv_weld), std::llround(d.y * inv_weld),
                             std::llround(d.z * inv_weld)};
        const auto [it, inserted] = weld_map.try_emplace(key, accum.size());
        if (inserted) {
            accum.emplace_back();
        }
        v_to_weld[i] = it->second;
    }

    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t a = indices[i + 0];
        const std::uint32_t b = indices[i + 1];
        const std::uint32_t c = indices[i + 2];
        if (a >= positions.size() || b >= positions.size() || c >= positions.size()) {
            continue;
        }
        const Vec3d fn = cross3(to_d(positions[b]) - to_d(positions[a]),
                                to_d(positions[c]) - to_d(positions[a]));
        const std::size_t wa = v_to_weld[a];
        const std::size_t wb = v_to_weld[b];
        const std::size_t wc = v_to_weld[c];
        accum[wa] = accum[wa] + fn;
        if (wb != wa) {
            accum[wb] = accum[wb] + fn;
        }
        if (wc != wa && wc != wb) {
            accum[wc] = accum[wc] + fn;
        }
    }
    std::vector<Vec3> out(positions.size());
    for (std::size_t i = 0; i < positions.size(); ++i) {
        out[i] = to_r(normalize3(accum[v_to_weld[i]]));
    }
    return out;
}

Vec3d interpolate_hit_normal(const SurfaceHit& hit, std::span<const std::uint32_t> indices,
                             std::span<const Vec3> normals) {
    const std::size_t base = static_cast<std::size_t>(hit.triangle) * 3U;
    if (base + 2 >= indices.size()) {
        return {0.0, 1.0, 0.0};
    }
    const std::uint32_t a = indices[base + 0];
    const std::uint32_t b = indices[base + 1];
    const std::uint32_t c = indices[base + 2];
    if (a >= normals.size() || b >= normals.size() || c >= normals.size()) {
        return {0.0, 1.0, 0.0};
    }
    const Vec3d n = (to_d(normals[a]) * static_cast<double>(hit.barycentric.x)) +
                    (to_d(normals[b]) * static_cast<double>(hit.barycentric.y)) +
                    (to_d(normals[c]) * static_cast<double>(hit.barycentric.z));
    return normalize3(n);
}

std::string_view closest_landmark_hint(std::string_view name,
                                       const std::vector<std::string_view>& names) {
    if (const std::string_view match = closest_match(name, names); !match.empty()) {
        return match;
    }
    if (name.starts_with("nose_tip")) {
        return "nose_bridge_3";
    }
    if (name == "chin") {
        return "jaw_08";
    }
    if (name.starts_with("mouth_corner_left")) {
        return "lip_outer_6";
    }
    if (name.starts_with("mouth_corner_right")) {
        return "lip_outer_0";
    }
    return {};
}

struct PcaFrame {
    Vec3d centroid;
    double diag = 1.0;
    Mat3d axes{};
};

PcaFrame compute_pca_frame(std::span<const Vec3> pts) {
    PcaFrame out;
    if (pts.empty()) {
        out.axes = {{{1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}, {0.0, 0.0, 1.0}}};
        return out;
    }
    std::vector<double> xs(pts.size());
    std::vector<double> ys(pts.size());
    std::vector<double> zs(pts.size());
    Vec3d lo = to_d(pts[0]);
    Vec3d hi = lo;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Vec3d p = to_d(pts[i]);
        xs[i] = p.x;
        ys[i] = p.y;
        zs[i] = p.z;
        lo.x = std::min(lo.x, p.x);
        lo.y = std::min(lo.y, p.y);
        lo.z = std::min(lo.z, p.z);
        hi.x = std::max(hi.x, p.x);
        hi.y = std::max(hi.y, p.y);
        hi.z = std::max(hi.z, p.z);
    }
    const double inv_n = 1.0 / static_cast<double>(pts.size());
    out.centroid = {ordered_sum(xs) * inv_n, ordered_sum(ys) * inv_n, ordered_sum(zs) * inv_n};
    out.diag = std::max(1e-6, norm3(hi - lo));

    for (std::size_t i = 0; i < pts.size(); ++i) {
        xs[i] -= out.centroid.x;
        ys[i] -= out.centroid.y;
        zs[i] -= out.centroid.z;
    }
    const double cxx = ordered_dot(xs, xs) * inv_n;
    const double cxy = ordered_dot(xs, ys) * inv_n;
    const double cxz = ordered_dot(xs, zs) * inv_n;
    const double cyy = ordered_dot(ys, ys) * inv_n;
    const double cyz = ordered_dot(ys, zs) * inv_n;
    const double czz = ordered_dot(zs, zs) * inv_n;

    DenseMatrix cov;
    cov.rows = 3;
    cov.cols = 3;
    cov.values = {cxx, cxy, cxz, cxy, cyy, cyz, cxz, cyz, czz};
    const SymmetricEigen eig = symmetric_eigen(std::move(cov), 64);

    std::array<int, 3> order = {0, 1, 2};
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        return eig.values[static_cast<std::size_t>(a)] > eig.values[static_cast<std::size_t>(b)];
    });
    for (int col = 0; col < 3; ++col) {
        const int src = order[static_cast<std::size_t>(col)];
        Vec3d v{eig.vectors.at(0, src), eig.vectors.at(1, src), eig.vectors.at(2, src)};
        v = normalize3(v);
        out.axes[0][static_cast<std::size_t>(col)] = v.x;
        out.axes[1][static_cast<std::size_t>(col)] = v.y;
        out.axes[2][static_cast<std::size_t>(col)] = v.z;
    }
    if (mat3_det(out.axes) < 0.0) {
        out.axes[0][2] = -out.axes[0][2];
        out.axes[1][2] = -out.axes[1][2];
        out.axes[2][2] = -out.axes[2][2];
    }
    return out;
}

std::vector<Mat3d> octahedral_rotations() {
    std::vector<Mat3d> out;
    out.reserve(24);
    constexpr std::array<std::array<int, 3>, 6> kPerms = {{
        {0, 1, 2},
        {0, 2, 1},
        {1, 0, 2},
        {1, 2, 0},
        {2, 0, 1},
        {2, 1, 0},
    }};
    for (const auto& perm : kPerms) {
        for (const double sx : {-1.0, 1.0}) {
            for (const double sy : {-1.0, 1.0}) {
                for (const double sz : {-1.0, 1.0}) {
                    Mat3d m{};
                    m[static_cast<std::size_t>(perm[0])][0] = sx;
                    m[static_cast<std::size_t>(perm[1])][1] = sy;
                    m[static_cast<std::size_t>(perm[2])][2] = sz;
                    if (mat3_det(m) > 0.5) {
                        out.push_back(m);
                    }
                }
            }
        }
    }
    return out;
}

std::vector<std::uint32_t> strided_sample(std::size_t total, std::size_t target) {
    std::vector<std::uint32_t> out;
    if (total == 0 || target == 0) {
        return out;
    }
    if (total <= target) {
        out.resize(total);
        for (std::size_t i = 0; i < total; ++i) {
            out[i] = static_cast<std::uint32_t>(i);
        }
        return out;
    }
    out.reserve(target);
    for (std::size_t k = 0; k < target; ++k) {
        const auto idx = static_cast<std::uint32_t>((k * total) / target);
        out.push_back(idx);
    }
    return out;
}

std::vector<Vec3> extract_skin_positions(const FaceBase& base) {
    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    std::vector<Vec3> out(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        out[i] = {static_cast<real_t>(skin.vertices[i].position[0]),
                  static_cast<real_t>(skin.vertices[i].position[1]),
                  static_cast<real_t>(skin.vertices[i].position[2])};
    }
    return out;
}

std::vector<Vec3> extract_skin_normals(const FaceBase& base) {
    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    std::vector<Vec3> out(skin.vertices.size());
    for (std::size_t i = 0; i < skin.vertices.size(); ++i) {
        out[i] = {static_cast<real_t>(skin.vertices[i].normal[0]),
                  static_cast<real_t>(skin.vertices[i].normal[1]),
                  static_cast<real_t>(skin.vertices[i].normal[2])};
    }
    return out;
}

struct TrimmedScore {
    Similarity sim;
    double score = std::numeric_limits<double>::infinity();
    double trimmed_mean = std::numeric_limits<double>::infinity();
};

TrimmedScore run_trimmed_icp(Similarity sim, const ScanMesh& scan,
                             std::span<const std::uint32_t> sample_indices,
                             const SurfaceTree& base_tree,
                             std::span<const std::uint32_t> base_indices,
                             std::span<const Vec3> base_normals,
                             const std::vector<std::pair<Vec3, Vec3>>& given_pairs, int rounds,
                             bool polish_plane) {
    const std::size_t n = sample_indices.size();
    std::vector<Vec3> from_pts;
    std::vector<Vec3> to_pts;
    std::vector<double> wts;
    struct Pair {
        Vec3 from;
        Vec3 to;
        Vec3d bn;
        double dist = 0.0;
        double ndot = 1.0;
    };
    std::vector<Pair> pairs;
    pairs.reserve(n);

    double last_score = std::numeric_limits<double>::infinity();
    double last_mean = std::numeric_limits<double>::infinity();

    for (int r = 0; r < rounds; ++r) {
        pairs.clear();
        for (const std::uint32_t si : sample_indices) {
            const Vec3 sp = scan.positions[si];
            const Vec3 tp = sim.apply(sp);
            const auto hit = base_tree.closest(tp);
            if (!hit) {
                continue;
            }
            const Vec3d sn = to_d(sim.rotate(scan.normals[si]));
            const Vec3d bn = interpolate_hit_normal(*hit, base_indices, base_normals);
            pairs.push_back({sp, hit->point, bn, hit->distance, dot3(sn, bn)});
        }
        if (pairs.size() < 4) {
            break;
        }
        std::vector<std::size_t> order(pairs.size());
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            if (pairs[a].dist != pairs[b].dist) {
                return pairs[a].dist < pairs[b].dist;
            }
            return a < b;
        });
        const std::size_t keep = std::max<std::size_t>(
            4, static_cast<std::size_t>(static_cast<double>(pairs.size()) * 0.9));

        from_pts.clear();
        to_pts.clear();
        wts.clear();
        from_pts.reserve(keep + given_pairs.size());
        to_pts.reserve(keep + given_pairs.size());
        wts.reserve(keep + given_pairs.size());

        std::vector<double> dists(keep);
        std::vector<double> npen(keep);
        for (std::size_t k = 0; k < keep; ++k) {
            const Pair& pr = pairs[order[k]];
            from_pts.push_back(pr.from);
            to_pts.push_back(pr.to);
            wts.push_back(pr.ndot >= 0.0 ? 1.0 : 0.2);
            dists[k] = pr.dist;
            npen[k] = std::max(0.0, 1.0 - pr.ndot);
        }
        for (const auto& [scan_lm, base_lm] : given_pairs) {
            from_pts.push_back(scan_lm);
            to_pts.push_back(base_lm);
            wts.push_back(10.0);
        }
        last_mean = ordered_sum(dists) / static_cast<double>(keep);
        const double mean_npen = ordered_sum(npen) / static_cast<double>(keep);
        last_score = last_mean + (0.015 * mean_npen);

        if (!polish_plane || r < 10) {
            sim = fit_similarity(from_pts, to_pts, wts);
        } else {
            DenseMatrix hmat;
            hmat.rows = 7;
            hmat.cols = 7;
            hmat.values.assign(49, 0.0);
            std::array<double, 7> gvec{};
            const auto add_eq = [&](const std::array<double, 7>& a, double rhs, double w) {
                for (int i = 0; i < 7; ++i) {
                    gvec[static_cast<std::size_t>(i)] += w * a[static_cast<std::size_t>(i)] * rhs;
                    for (int j = i; j < 7; ++j) {
                        hmat.at(i, j) +=
                            w * a[static_cast<std::size_t>(i)] * a[static_cast<std::size_t>(j)];
                    }
                }
            };
            const double p2p_w = r < 16 ? 0.002 : 1e-5;
            for (std::size_t k = 0; k < keep; ++k) {
                const Pair& pr = pairs[order[k]];
                const Vec3d p = to_d(sim.apply(pr.from));
                const Vec3d q = to_d(pr.to);
                const Vec3d bn = pr.bn;
                const Vec3d pxn = cross3(p, bn);
                const double w = pr.ndot >= 0.0 ? 1.0 : 0.1;
                add_eq({bn.x, bn.y, bn.z, pxn.x, pxn.y, pxn.z, dot3(bn, p)}, dot3(bn, q - p), w);
                add_eq({1.0, 0.0, 0.0, 0.0, p.z, -p.y, p.x}, q.x - p.x, p2p_w * w);
                add_eq({0.0, 1.0, 0.0, -p.z, 0.0, p.x, p.y}, q.y - p.y, p2p_w * w);
                add_eq({0.0, 0.0, 1.0, p.y, -p.x, 0.0, p.z}, q.z - p.z, p2p_w * w);
            }
            for (const auto& [scan_lm, base_lm] : given_pairs) {
                const Vec3d p = to_d(sim.apply(scan_lm));
                const Vec3d q = to_d(base_lm);
                add_eq({1.0, 0.0, 0.0, 0.0, p.z, -p.y, p.x}, q.x - p.x, 10.0);
                add_eq({0.0, 1.0, 0.0, -p.z, 0.0, p.x, p.y}, q.y - p.y, 10.0);
                add_eq({0.0, 0.0, 1.0, p.y, -p.x, 0.0, p.z}, q.z - p.z, 10.0);
            }
            for (int i = 0; i < 7; ++i) {
                hmat.at(i, i) += 1e-8;
                for (int j = i + 1; j < 7; ++j) {
                    hmat.at(j, i) = hmat.at(i, j);
                }
            }
            if (auto solved = solve_spd(std::move(hmat), gvec); solved) {
                const std::vector<double>& dx = solved.value();
                const Vec3d domega{dx[3], dx[4], dx[5]};
                const double ang = norm3(domega);
                double step = 1.0;
                if (ang > 0.25) {
                    step = 0.25 / ang;
                }
                Similarity delta;
                delta.translation = to_r({dx[0] * step, dx[1] * step, dx[2] * step});
                delta.rotation = to_qr(exp_axis_angle(domega * step));
                delta.scale = std::clamp(1.0 + (dx[6] * step), 0.75, 1.33);
                sim = delta.compose(sim);
            } else {
                sim = fit_similarity(from_pts, to_pts, wts);
            }
        }
    }

    pairs.clear();
    for (const std::uint32_t si : sample_indices) {
        const Vec3 sp = scan.positions[si];
        const Vec3 tp = sim.apply(sp);
        const auto hit = base_tree.closest(tp);
        if (!hit) {
            continue;
        }
        const Vec3d sn = to_d(sim.rotate(scan.normals[si]));
        const Vec3d bn = interpolate_hit_normal(*hit, base_indices, base_normals);
        pairs.push_back({sp, hit->point, bn, hit->distance, dot3(sn, bn)});
    }
    if (pairs.size() >= 4) {
        std::vector<std::size_t> order(pairs.size());
        for (std::size_t i = 0; i < pairs.size(); ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            if (pairs[a].dist != pairs[b].dist) {
                return pairs[a].dist < pairs[b].dist;
            }
            return a < b;
        });
        const std::size_t keep = std::max<std::size_t>(
            4, static_cast<std::size_t>(static_cast<double>(pairs.size()) * 0.9));
        std::vector<double> dists(keep);
        std::vector<double> npen(keep);
        for (std::size_t k = 0; k < keep; ++k) {
            dists[k] = pairs[order[k]].dist;
            npen[k] = std::max(0.0, 1.0 - pairs[order[k]].ndot);
        }
        last_mean = ordered_sum(dists) / static_cast<double>(keep);
        last_score = last_mean + (0.015 * (ordered_sum(npen) / static_cast<double>(keep)));
    }
    return {.sim = sim, .score = last_score, .trimmed_mean = last_mean};
}

}

Vec3 Similarity::apply(Vec3 p) const {
    const Vec3d rp = quat_rotate(to_qd(rotation), to_d(p));
    return to_r((rp * scale) + to_d(translation));
}

Vec3 Similarity::rotate(Vec3 v) const {
    return to_r(quat_rotate(to_qd(rotation), to_d(v)));
}

Similarity Similarity::inverse() const {
    const Quatd q = to_qd(rotation);
    const Quatd qi = normalize_quat({-q.x, -q.y, -q.z, q.w});
    const double inv_s = scale > 1e-12 ? (1.0 / scale) : 1.0;
    const Vec3d rt = quat_rotate(qi, to_d(translation));
    return {.rotation = to_qr(qi), .translation = to_r(rt * (-inv_s)), .scale = inv_s};
}

Similarity Similarity::compose(const Similarity& inner) const {
    const Quatd q_out = to_qd(rotation);
    const Quatd q_in = to_qd(inner.rotation);
    Similarity out;
    out.rotation = to_qr(quat_mul(q_out, q_in));
    out.scale = scale * inner.scale;
    out.translation = apply(inner.translation);
    return out;
}

Similarity fit_similarity(std::span<const Vec3> from, std::span<const Vec3> to,
                          std::span<const double> weights) {
    Similarity out;
    const std::size_t n = std::min(from.size(), to.size());
    if (n < 3) {
        return out;
    }
    const bool use_weights = weights.size() >= n;

    std::vector<double> w(n, 1.0);
    std::vector<double> wfx(n);
    std::vector<double> wfy(n);
    std::vector<double> wfz(n);
    std::vector<double> wtx(n);
    std::vector<double> wty(n);
    std::vector<double> wtz(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double wi = use_weights ? weights[i] : 1.0;
        const double clean_w = (std::isfinite(wi) && wi > 0.0) ? wi : 0.0;
        w[i] = clean_w;
        wfx[i] = clean_w * static_cast<double>(from[i].x);
        wfy[i] = clean_w * static_cast<double>(from[i].y);
        wfz[i] = clean_w * static_cast<double>(from[i].z);
        wtx[i] = clean_w * static_cast<double>(to[i].x);
        wty[i] = clean_w * static_cast<double>(to[i].y);
        wtz[i] = clean_w * static_cast<double>(to[i].z);
    }
    const double w_sum = ordered_sum(w);
    if (w_sum <= 1e-18) {
        return out;
    }
    const Vec3d c_from{ordered_sum(wfx) / w_sum, ordered_sum(wfy) / w_sum,
                       ordered_sum(wfz) / w_sum};
    const Vec3d c_to{ordered_sum(wtx) / w_sum, ordered_sum(wty) / w_sum, ordered_sum(wtz) / w_sum};

    std::vector<double> ax(n);
    std::vector<double> ay(n);
    std::vector<double> az(n);
    std::vector<double> bx(n);
    std::vector<double> by(n);
    std::vector<double> bz(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double sw = std::sqrt(w[i]);
        ax[i] = (static_cast<double>(from[i].x) - c_from.x) * sw;
        ay[i] = (static_cast<double>(from[i].y) - c_from.y) * sw;
        az[i] = (static_cast<double>(from[i].z) - c_from.z) * sw;
        bx[i] = (static_cast<double>(to[i].x) - c_to.x) * sw;
        by[i] = (static_cast<double>(to[i].y) - c_to.y) * sw;
        bz[i] = (static_cast<double>(to[i].z) - c_to.z) * sw;
    }

    const double var_from = ordered_dot(ax, ax) + ordered_dot(ay, ay) + ordered_dot(az, az);
    const double var_to = ordered_dot(bx, bx) + ordered_dot(by, by) + ordered_dot(bz, bz);
    if (var_from <= 1e-18 || var_to <= 1e-18) {
        out.translation = to_r(c_to - c_from);
        return out;
    }

    const double sxx = ordered_dot(ax, bx);
    const double sxy = ordered_dot(ax, by);
    const double sxz = ordered_dot(ax, bz);
    const double syx = ordered_dot(ay, bx);
    const double syy = ordered_dot(ay, by);
    const double syz = ordered_dot(ay, bz);
    const double szx = ordered_dot(az, bx);
    const double szy = ordered_dot(az, by);
    const double szz = ordered_dot(az, bz);

    DenseMatrix nmat;
    nmat.rows = 4;
    nmat.cols = 4;
    nmat.values = {
        sxx + syy + szz, syz - szy, szx - sxz, sxy - syx,        syz - szy,        sxx - syy - szz,
        sxy + syx,       szx + sxz, szx - sxz, sxy + syx,        -sxx + syy - szz, syz + szy,
        sxy - syx,       szx + sxz, syz + szy, -sxx - syy + szz,
    };
    const SymmetricEigen eig = symmetric_eigen(std::move(nmat), 64);
    int best_col = 0;
    for (int c = 1; c < 4; ++c) {
        if (eig.values[static_cast<std::size_t>(c)] >
            eig.values[static_cast<std::size_t>(best_col)]) {
            best_col = c;
        }
    }
    const Quatd q = normalize_quat({eig.vectors.at(1, best_col), eig.vectors.at(2, best_col),
                                    eig.vectors.at(3, best_col), eig.vectors.at(0, best_col)});

    std::vector<double> dots(n);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3d ra = quat_rotate(q, {ax[i], ay[i], az[i]});
        dots[i] = dot3(ra, {bx[i], by[i], bz[i]});
    }
    const double num = ordered_sum(dots);
    const double s = num > 1e-12 ? (num / var_from) : std::sqrt(var_to / var_from);

    out.rotation = to_qr(q);
    out.scale = s > 1e-9 ? s : 1.0;
    out.translation = to_r(c_to - (quat_rotate(q, c_from) * out.scale));
    return out;
}

Result<ScanMesh> prepare_scan(const Model& scan, const ModelReader& /*read*/) {
    if (scan.meshes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "scan model has no meshes");
    }

    std::vector<Vec3> raw_pos;
    std::vector<Vec2> raw_uv;
    std::vector<std::uint32_t> raw_idx;

    const std::vector<world::Affine3D> globals =
        scan.nodes.empty() ? std::vector<world::Affine3D>{} : node_globals(scan, rest_pose(scan));

    const auto append_mesh = [&](std::size_t mesh_idx, const world::Affine3D& xf) {
        if (mesh_idx >= scan.meshes.size()) {
            return;
        }
        const ModelMesh& mesh = scan.meshes[mesh_idx];
        for (const ModelSurface& surf : mesh.surfaces) {
            const auto base_v = static_cast<std::uint32_t>(raw_pos.size());
            raw_pos.reserve(raw_pos.size() + surf.vertices.size());
            raw_uv.reserve(raw_uv.size() + surf.vertices.size());
            for (const render::Vertex3D& v : surf.vertices) {
                const Vec3 p = xf.apply({static_cast<real_t>(v.position[0]),
                                         static_cast<real_t>(v.position[1]),
                                         static_cast<real_t>(v.position[2])});
                raw_pos.push_back(p);
                raw_uv.push_back({static_cast<real_t>(v.uv[0]), static_cast<real_t>(v.uv[1])});
            }
            for (std::size_t i = 0; i + 2 < surf.indices.size(); i += 3) {
                const std::uint32_t a = surf.indices[i + 0];
                const std::uint32_t b = surf.indices[i + 1];
                const std::uint32_t c = surf.indices[i + 2];
                if (a >= surf.vertices.size() || b >= surf.vertices.size() ||
                    c >= surf.vertices.size() || a == b || b == c || c == a) {
                    continue;
                }
                raw_idx.push_back(base_v + a);
                raw_idx.push_back(base_v + b);
                raw_idx.push_back(base_v + c);
            }
        }
    };

    if (!scan.parts.empty()) {
        for (const ModelPart& part : scan.parts) {
            world::Affine3D xf = part.transform;
            if (part.node_index >= 0 &&
                static_cast<std::size_t>(part.node_index) < globals.size()) {
                xf = globals[static_cast<std::size_t>(part.node_index)];
            }
            append_mesh(part.mesh, xf);
        }
    } else {
        for (std::size_t m = 0; m < scan.meshes.size(); ++m) {
            append_mesh(m, world::Affine3D{});
        }
    }

    if (raw_pos.empty() || raw_idx.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan model has no triangles");
    }

    Vec3d lo = to_d(raw_pos[0]);
    Vec3d hi = lo;
    for (const Vec3& p : raw_pos) {
        const Vec3d d = to_d(p);
        lo.x = std::min(lo.x, d.x);
        lo.y = std::min(lo.y, d.y);
        lo.z = std::min(lo.z, d.z);
        hi.x = std::max(hi.x, d.x);
        hi.y = std::max(hi.y, d.y);
        hi.z = std::max(hi.z, d.z);
    }
    const double diag = std::max(1e-6, norm3(hi - lo));
    const double inv_weld = 1.0 / (diag * 1e-5);

    using WeldKey = std::array<std::int64_t, 3>;
    std::map<WeldKey, std::uint32_t> weld_map;
    std::vector<std::uint32_t> v_to_weld(raw_pos.size(), 0);
    std::uint32_t weld_count = 0;
    for (std::size_t i = 0; i < raw_pos.size(); ++i) {
        const WeldKey key = {
            std::llround(static_cast<double>(raw_pos[i].x) * inv_weld),
            std::llround(static_cast<double>(raw_pos[i].y) * inv_weld),
            std::llround(static_cast<double>(raw_pos[i].z) * inv_weld),
        };
        const auto [it, inserted] = weld_map.try_emplace(key, weld_count);
        if (inserted) {
            ++weld_count;
        }
        v_to_weld[i] = it->second;
    }

    const std::size_t tri_count = raw_idx.size() / 3;
    std::vector<std::vector<std::uint32_t>> weld_to_tris(weld_count);
    for (std::size_t t = 0; t < tri_count; ++t) {
        const std::uint32_t wa = v_to_weld[raw_idx[(t * 3) + 0]];
        const std::uint32_t wb = v_to_weld[raw_idx[(t * 3) + 1]];
        const std::uint32_t wc = v_to_weld[raw_idx[(t * 3) + 2]];
        weld_to_tris[wa].push_back(static_cast<std::uint32_t>(t));
        if (wb != wa) {
            weld_to_tris[wb].push_back(static_cast<std::uint32_t>(t));
        }
        if (wc != wa && wc != wb) {
            weld_to_tris[wc].push_back(static_cast<std::uint32_t>(t));
        }
    }

    std::vector<std::int32_t> tri_comp(tri_count, -1);
    std::vector<std::size_t> comp_sizes;
    std::queue<std::uint32_t> q;
    for (std::size_t t = 0; t < tri_count; ++t) {
        if (tri_comp[t] >= 0) {
            continue;
        }
        const auto cid = static_cast<std::int32_t>(comp_sizes.size());
        std::size_t count = 0;
        tri_comp[t] = cid;
        q.push(static_cast<std::uint32_t>(t));
        while (!q.empty()) {
            const std::uint32_t cur = q.front();
            q.pop();
            ++count;
            for (std::size_t k = 0; k < 3; ++k) {
                const std::uint32_t wv =
                    v_to_weld[raw_idx[(static_cast<std::size_t>(cur) * 3) + k]];
                for (const std::uint32_t nb : weld_to_tris[wv]) {
                    if (tri_comp[nb] < 0) {
                        tri_comp[nb] = cid;
                        q.push(nb);
                    }
                }
            }
        }
        comp_sizes.push_back(count);
    }

    std::size_t largest = 0;
    for (const std::size_t sz : comp_sizes) {
        largest = std::max(largest, sz);
    }
    const double min_keep = static_cast<double>(largest) * 0.05;

    std::vector<std::int32_t> remap(raw_pos.size(), -1);
    ScanMesh out;
    out.positions.reserve(raw_pos.size());
    out.uvs.reserve(raw_uv.size());
    out.indices.reserve(raw_idx.size());
    for (std::size_t t = 0; t < tri_count; ++t) {
        if (static_cast<double>(comp_sizes[static_cast<std::size_t>(tri_comp[t])]) < min_keep) {
            continue;
        }
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t vi = raw_idx[(t * 3) + k];
            if (remap[vi] < 0) {
                remap[vi] = static_cast<std::int32_t>(out.positions.size());
                out.positions.push_back(raw_pos[vi]);
                out.uvs.push_back(raw_uv[vi]);
            }
            out.indices.push_back(static_cast<std::uint32_t>(remap[vi]));
        }
    }
    if (out.indices.empty()) {
        return make_error(ErrorCode::InvalidArgument, "scan has no remaining triangles");
    }
    out.normals = compute_vertex_normals(out.positions, out.indices);
    return out;
}

Result<Alignment> align_scan(const FaceBase& base, const ScanMesh& scan,
                             const std::vector<std::pair<std::string, Vec3>>& given) {
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no skin surface");
    }
    if (scan.positions.empty() || scan.indices.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is empty");
    }

    const auto& lm_names = world::standard_landmark_names();
    std::unordered_map<std::string_view, std::size_t> name_to_lm;
    name_to_lm.reserve(lm_names.size());
    for (std::size_t i = 0; i < lm_names.size(); ++i) {
        name_to_lm.emplace(lm_names[i], i);
    }

    const std::vector<Vec3> base_pos = extract_skin_positions(base);
    const std::vector<Vec3> base_nrm = extract_skin_normals(base);
    const auto& base_idx = base.rest.meshes[0].surfaces[0].indices;

    std::vector<std::optional<Vec3>> given_by_idx(base.landmarks.size());
    std::vector<Vec3> given_scan_pts;
    std::vector<Vec3> given_base_pts;
    std::vector<std::pair<Vec3, Vec3>> given_pairs;
    for (const auto& [name, pt] : given) {
        const auto it = name_to_lm.find(name);
        if (it == name_to_lm.end() || it->second >= base.landmarks.size()) {
            const std::string_view hint = closest_landmark_hint(name, lm_names);
            std::string msg = "unknown landmark \"" + name + "\"";
            if (!hint.empty()) {
                msg += "; did you mean " + std::string(hint) + "?";
            }
            return make_error(ErrorCode::InvalidArgument, std::move(msg));
        }
        if (!std::isfinite(static_cast<double>(pt.x)) ||
            !std::isfinite(static_cast<double>(pt.y)) ||
            !std::isfinite(static_cast<double>(pt.z))) {
            return make_error(ErrorCode::InvalidArgument,
                              "landmark \"" + name + "\" has non-finite coordinates");
        }
        if (given_by_idx[it->second].has_value()) {
            return make_error(ErrorCode::InvalidArgument, "duplicate landmark \"" + name + "\"");
        }
        const std::uint32_t bv = base.landmarks[it->second];
        if (bv >= base_pos.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "base landmark index out of range for \"" + name + "\"");
        }
        given_by_idx[it->second] = pt;
        given_scan_pts.push_back(pt);
        given_base_pts.push_back(base_pos[bv]);
        given_pairs.emplace_back(pt, base_pos[bv]);
    }

    Alignment out;
    if (given_scan_pts.size() >= 5) {
        out.to_base = fit_similarity(given_scan_pts, given_base_pts);
    } else {
        const PcaFrame base_pca = compute_pca_frame(base_pos);
        const PcaFrame scan_pca = compute_pca_frame(scan.positions);
        const Mat3d scan_axes_t = mat3_transpose(scan_pca.axes);
        const double init_scale = base_pca.diag / scan_pca.diag;

        const SurfaceTree base_tree(base_pos, base_idx);
        const std::vector<std::uint32_t> coarse_sample = strided_sample(scan.positions.size(), 512);
        const std::vector<std::uint32_t> fine_sample = strided_sample(scan.positions.size(), 1500);

        const std::vector<Mat3d> rots = octahedral_rotations();
        std::vector<TrimmedScore> candidates;
        candidates.reserve(rots.size());
        for (const Mat3d& perm : rots) {
            const Mat3d rot_m = mat3_mul(mat3_mul(base_pca.axes, perm), scan_axes_t);
            const Quatd q = mat3_to_quat(rot_m);
            Similarity init_sim;
            init_sim.rotation = to_qr(q);
            init_sim.scale = init_scale;
            init_sim.translation =
                to_r(base_pca.centroid - (quat_rotate(q, scan_pca.centroid) * init_scale));
            candidates.push_back(run_trimmed_icp(init_sim, scan, coarse_sample, base_tree, base_idx,
                                                 base_nrm, given_pairs, 10, false));
        }

        std::sort(candidates.begin(), candidates.end(),
                  [](const TrimmedScore& a, const TrimmedScore& b) { return a.score < b.score; });

        const std::size_t refine_count = std::min<std::size_t>(3, candidates.size());
        TrimmedScore best;
        for (std::size_t c = 0; c < refine_count; ++c) {
            const TrimmedScore refined =
                run_trimmed_icp(candidates[c].sim, scan, fine_sample, base_tree, base_idx, base_nrm,
                                given_pairs, 30, true);
            if (refined.score < best.score) {
                best = refined;
            }
        }
        out.to_base = best.sim;
    }

    const SurfaceTree scan_tree(scan.positions, scan.indices);
    const Similarity inv = out.to_base.inverse();
    out.landmarks.resize(base.landmarks.size());
    for (std::size_t i = 0; i < base.landmarks.size(); ++i) {
        if (given_by_idx[i].has_value()) {
            out.landmarks[i] = *given_by_idx[i];
            continue;
        }
        const std::uint32_t bv = base.landmarks[i];
        const Vec3 query = inv.apply(bv < base_pos.size() ? base_pos[bv] : Vec3{});
        const auto hit = scan_tree.closest(query);
        out.landmarks[i] = hit ? hit->point : query;
        if (i < lm_names.size()) {
            out.guessed.emplace_back(lm_names[i]);
        }
    }
    return out;
}

Result<ShapeFit> fit_shape(const FaceBase& base, const ScanMesh& scan, const Alignment& alignment,
                           int rounds) {
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no skin surface");
    }
    if (scan.positions.empty() || scan.indices.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is empty");
    }
    if (rounds < 1) {
        return make_error(ErrorCode::InvalidArgument, "rounds must be at least 1");
    }

    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    const std::size_t vcount = skin.vertices.size();
    const std::size_t mcount = base.identity.size();
    const std::vector<Vec3> rest_pos = extract_skin_positions(base);

    struct ModeEntry {
        std::size_t mode = 0;
        Vec3d offset;
    };
    std::vector<std::vector<ModeEntry>> vert_modes(vcount);
    for (std::size_t m = 0; m < mcount; ++m) {
        const FaceMode& fm = base.identity[m];
        const auto sig = static_cast<double>(fm.sigma);
        const std::size_t n = std::min(fm.vertices.size(), fm.offsets.size());
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint32_t v = fm.vertices[k];
            if (v < vcount) {
                vert_modes[v].push_back({m, to_d(fm.offsets[k]) * sig});
            }
        }
    }

    const auto& lm_names = world::standard_landmark_names();
    std::set<std::string_view> guessed_set;
    for (const std::string& g : alignment.guessed) {
        guessed_set.insert(g);
    }
    std::vector<std::size_t> active_lms;
    for (std::size_t i = 0; i < base.landmarks.size() && i < alignment.landmarks.size(); ++i) {
        if (i < lm_names.size() && !guessed_set.contains(lm_names[i]) &&
            base.landmarks[i] < vcount) {
            active_lms.push_back(i);
        }
    }

    const SurfaceTree scan_tree(scan.positions, scan.indices);

    ShapeFit out;
    out.weights.assign(mcount, 0.0);
    out.to_base = alignment.to_base;
    out.round_mean_mm.reserve(static_cast<std::size_t>(rounds));

    const auto eval_positions = [&](const std::vector<double>& w) {
        std::vector<Vec3> pos = rest_pos;
        for (std::size_t v = 0; v < vcount; ++v) {
            Vec3d p = to_d(rest_pos[v]);
            for (const ModeEntry& me : vert_modes[v]) {
                p = p + (me.offset * w[me.mode]);
            }
            pos[v] = to_r(p);
        }
        return pos;
    };

    const auto measure_mean_mm = [&](const std::vector<Vec3>& pos, const std::vector<Vec3>& nrms,
                                     const Similarity& sim, double& out_mean_mm) -> std::size_t {
        const Similarity inv = sim.inverse();
        const double max_scan_dist = 0.010 / std::max(1e-9, sim.scale);
        std::vector<double> dists;
        dists.reserve(vcount);
        for (std::size_t v = 0; v < vcount; ++v) {
            const auto hit = scan_tree.closest(inv.apply(pos[v]), max_scan_dist);
            if (!hit) {
                continue;
            }
            const Vec3d q = to_d(sim.apply(hit->point));
            const double dist = norm3(q - to_d(pos[v]));
            if (dist > 0.010) {
                continue;
            }
            const Vec3d nq = normalize3(
                to_d(sim.rotate(to_r(interpolate_hit_normal(*hit, scan.indices, scan.normals)))));
            if (dot3(to_d(nrms[v]), nq) < 0.5) {
                continue;
            }
            dists.push_back(dist * 1000.0);
        }
        if (dists.empty()) {
            out_mean_mm = std::numeric_limits<double>::infinity();
            return 0;
        }
        out_mean_mm = ordered_sum(dists) / static_cast<double>(dists.size());
        return dists.size();
    };

    const int nvars = static_cast<int>(mcount) + 7;
    double prev_mean_mm = std::numeric_limits<double>::infinity();

    for (int r = 0; r < rounds; ++r) {
        const std::vector<Vec3> cur_pos = eval_positions(out.weights);
        const std::vector<Vec3> cur_nrm = compute_vertex_normals(cur_pos, skin.indices);
        const Similarity inv = out.to_base.inverse();
        const double max_scan_dist = 0.010 / std::max(1e-9, out.to_base.scale);

        DenseMatrix hmat;
        hmat.rows = nvars;
        hmat.cols = nvars;
        hmat.values.assign(static_cast<std::size_t>(nvars) * static_cast<std::size_t>(nvars), 0.0);
        std::vector<double> gvec(static_cast<std::size_t>(nvars), 0.0);

        struct SparseRow {
            std::vector<std::pair<int, double>> entries;
            double rhs = 0.0;
            double weight = 1.0;
        };
        const auto add_row = [&](const SparseRow& row) {
            const double w = row.weight;
            for (std::size_t a = 0; a < row.entries.size(); ++a) {
                const int ia = row.entries[a].first;
                const double va = row.entries[a].second;
                gvec[static_cast<std::size_t>(ia)] += w * va * row.rhs;
                for (std::size_t b = a; b < row.entries.size(); ++b) {
                    const int ib = row.entries[b].first;
                    const double vb = row.entries[b].second;
                    hmat.at(ia, ib) += w * va * vb;
                }
            }
        };

        std::vector<double> active_dists;
        active_dists.reserve(vcount);
        SparseRow row;
        row.entries.reserve(mcount + 7);

        for (std::size_t v = 0; v < vcount; ++v) {
            const auto hit = scan_tree.closest(inv.apply(cur_pos[v]), max_scan_dist);
            if (!hit) {
                continue;
            }
            const Vec3d p = to_d(cur_pos[v]);
            const Vec3d q = to_d(out.to_base.apply(hit->point));
            const double dist = norm3(q - p);
            if (dist > 0.010) {
                continue;
            }
            const Vec3d nq = normalize3(to_d(out.to_base.rotate(
                to_r(interpolate_hit_normal(*hit, scan.indices, scan.normals)))));
            if (dot3(to_d(cur_nrm[v]), nq) < 0.5) {
                continue;
            }
            active_dists.push_back(dist * 1000.0);

            const Vec3d p_mm = p * 1000.0;
            const Vec3d q_mm = q * 1000.0;
            const Vec3d q_x_n = cross3(q_mm, nq);

            row.entries.clear();
            for (const ModeEntry& me : vert_modes[v]) {
                const double coeff = dot3(nq, me.offset * 1000.0);
                if (std::abs(coeff) > 1e-12) {
                    row.entries.emplace_back(static_cast<int>(me.mode), coeff);
                }
            }
            const int base_sim = static_cast<int>(mcount);
            row.entries.emplace_back(base_sim + 0, -nq.x);
            row.entries.emplace_back(base_sim + 1, -nq.y);
            row.entries.emplace_back(base_sim + 2, -nq.z);
            row.entries.emplace_back(base_sim + 3, -q_x_n.x);
            row.entries.emplace_back(base_sim + 4, -q_x_n.y);
            row.entries.emplace_back(base_sim + 5, -q_x_n.z);
            row.entries.emplace_back(base_sim + 6, -dot3(nq, q_mm));
            row.rhs = dot3(nq, q_mm - p_mm);
            row.weight = 1.0;
            add_row(row);

            for (int axis = 0; axis < 3; ++axis) {
                row.entries.clear();
                for (const ModeEntry& me : vert_modes[v]) {
                    double comp = me.offset.z;
                    if (axis == 0) {
                        comp = me.offset.x;
                    } else if (axis == 1) {
                        comp = me.offset.y;
                    }
                    const double c = comp * 1000.0;
                    if (std::abs(c) > 1e-12) {
                        row.entries.emplace_back(static_cast<int>(me.mode), c);
                    }
                }
                row.entries.emplace_back(base_sim + axis, -1.0);
                if (axis == 0) {
                    row.entries.emplace_back(base_sim + 4, -q_mm.z);
                    row.entries.emplace_back(base_sim + 5, q_mm.y);
                    row.entries.emplace_back(base_sim + 6, -q_mm.x);
                    row.rhs = q_mm.x - p_mm.x;
                } else if (axis == 1) {
                    row.entries.emplace_back(base_sim + 3, q_mm.z);
                    row.entries.emplace_back(base_sim + 5, -q_mm.x);
                    row.entries.emplace_back(base_sim + 6, -q_mm.y);
                    row.rhs = q_mm.y - p_mm.y;
                } else {
                    row.entries.emplace_back(base_sim + 3, -q_mm.y);
                    row.entries.emplace_back(base_sim + 4, q_mm.x);
                    row.entries.emplace_back(base_sim + 6, -q_mm.z);
                    row.rhs = q_mm.z - p_mm.z;
                }
                row.weight = 0.02;
                add_row(row);
            }
        }

        const int base_sim = static_cast<int>(mcount);
        for (const std::size_t li : active_lms) {
            const std::uint32_t v = base.landmarks[li];
            const Vec3d p_mm = to_d(cur_pos[v]) * 1000.0;
            const Vec3d q_mm = to_d(out.to_base.apply(alignment.landmarks[li])) * 1000.0;
            for (int axis = 0; axis < 3; ++axis) {
                row.entries.clear();
                for (const ModeEntry& me : vert_modes[v]) {
                    double comp = me.offset.z;
                    if (axis == 0) {
                        comp = me.offset.x;
                    } else if (axis == 1) {
                        comp = me.offset.y;
                    }
                    const double c = comp * 1000.0;
                    if (std::abs(c) > 1e-12) {
                        row.entries.emplace_back(static_cast<int>(me.mode), c);
                    }
                }
                row.entries.emplace_back(base_sim + axis, -1.0);
                if (axis == 0) {
                    row.entries.emplace_back(base_sim + 4, -q_mm.z);
                    row.entries.emplace_back(base_sim + 5, q_mm.y);
                    row.entries.emplace_back(base_sim + 6, -q_mm.x);
                    row.rhs = q_mm.x - p_mm.x;
                } else if (axis == 1) {
                    row.entries.emplace_back(base_sim + 3, q_mm.z);
                    row.entries.emplace_back(base_sim + 5, -q_mm.x);
                    row.entries.emplace_back(base_sim + 6, -q_mm.y);
                    row.rhs = q_mm.y - p_mm.y;
                } else {
                    row.entries.emplace_back(base_sim + 3, -q_mm.y);
                    row.entries.emplace_back(base_sim + 4, q_mm.x);
                    row.entries.emplace_back(base_sim + 6, -q_mm.z);
                    row.rhs = q_mm.z - p_mm.z;
                }
                row.weight = 10.0;
                add_row(row);
            }
        }

        if (active_dists.empty()) {
            out.round_mean_mm.push_back(std::isfinite(prev_mean_mm) ? prev_mean_mm : 0.0);
            continue;
        }
        const double cur_mean_mm =
            ordered_sum(active_dists) / static_cast<double>(active_dists.size());
        if (r == 0) {
            prev_mean_mm = cur_mean_mm;
        }

        for (std::size_t m = 0; m < mcount; ++m) {
            hmat.at(static_cast<int>(m), static_cast<int>(m)) += 0.05;
            gvec[m] -= 0.05 * out.weights[m];
        }
        for (int k = 0; k < 7; ++k) {
            hmat.at(base_sim + k, base_sim + k) += 1e-6;
        }
        for (int i = 0; i < nvars; ++i) {
            for (int j = i + 1; j < nvars; ++j) {
                hmat.at(j, i) = hmat.at(i, j);
            }
        }

        auto solved = solve_spd(std::move(hmat), gvec);
        if (!solved) {
            out.round_mean_mm.push_back(prev_mean_mm);
            continue;
        }
        const std::vector<double>& dx = solved.value();

        double accepted_mean = prev_mean_mm;
        std::vector<double> best_w = out.weights;
        Similarity best_sim = out.to_base;
        for (const double alpha : {1.0, 0.5, 0.25, 0.125}) {
            std::vector<double> cand_w(mcount);
            for (std::size_t m = 0; m < mcount; ++m) {
                cand_w[m] = out.weights[m] + (alpha * dx[m]);
            }
            const std::size_t bs = mcount;
            const Vec3d dt_m{alpha * dx[bs + 0U] * 0.001, alpha * dx[bs + 1U] * 0.001,
                             alpha * dx[bs + 2U] * 0.001};
            const Vec3d domega{alpha * dx[bs + 3U], alpha * dx[bs + 4U], alpha * dx[bs + 5U]};
            const double ds = alpha * dx[bs + 6U];
            Similarity delta_sim;
            delta_sim.rotation = to_qr(exp_axis_angle(domega));
            delta_sim.scale = std::clamp(1.0 + ds, 0.5, 2.0);
            delta_sim.translation = to_r(dt_m);
            const Similarity cand_sim = delta_sim.compose(out.to_base);

            const std::vector<Vec3> cand_pos = eval_positions(cand_w);
            const std::vector<Vec3> cand_nrm = compute_vertex_normals(cand_pos, skin.indices);
            double cand_mean = std::numeric_limits<double>::infinity();
            if (measure_mean_mm(cand_pos, cand_nrm, cand_sim, cand_mean) > 0 &&
                cand_mean <= prev_mean_mm) {
                accepted_mean = cand_mean;
                best_w = std::move(cand_w);
                best_sim = cand_sim;
                break;
            }
        }
        out.weights = std::move(best_w);
        out.to_base = best_sim;
        prev_mean_mm = accepted_mean;
        out.round_mean_mm.push_back(accepted_mean);
    }

    return out;
}

Result<Refinement> refine_fit(const FaceBase& base, const ScanMesh& scan, const ShapeFit& fit,
                              int rounds) {
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no skin surface");
    }
    if (scan.positions.empty() || scan.indices.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is empty");
    }
    if (rounds < 1) {
        return make_error(ErrorCode::InvalidArgument, "rounds must be at least 1");
    }

    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    const std::size_t vcount = skin.vertices.size();
    const std::size_t total_verts = base.vertex_count();

    std::vector<Vec3> fitted_skin = extract_skin_positions(base);
    const std::size_t mode_count = std::min(fit.weights.size(), base.identity.size());
    for (std::size_t m = 0; m < mode_count; ++m) {
        const double w = fit.weights[m];
        if (w == 0.0) {
            continue;
        }
        const FaceMode& fm = base.identity[m];
        const double ws = w * static_cast<double>(fm.sigma);
        const std::size_t n = std::min(fm.vertices.size(), fm.offsets.size());
        for (std::size_t k = 0; k < n; ++k) {
            const std::uint32_t v = fm.vertices[k];
            if (v < vcount) {
                fitted_skin[v] = to_r(to_d(fitted_skin[v]) + (to_d(fm.offsets[k]) * ws));
            }
        }
    }

    std::vector<Vec3> scan_base_pos(scan.positions.size());
    for (std::size_t i = 0; i < scan.positions.size(); ++i) {
        scan_base_pos[i] = fit.to_base.apply(scan.positions[i]);
    }
    const SurfaceTree scan_tree(scan_base_pos, scan.indices);

    using WeldKey = std::array<std::int64_t, 3>;
    std::map<WeldKey, std::uint32_t> weld_map;
    std::vector<std::uint32_t> v_to_weld(vcount, 0);
    std::vector<Vec3d> weld_rest;
    weld_rest.reserve(vcount);
    for (std::size_t i = 0; i < vcount; ++i) {
        const Vec3d p = to_d(fitted_skin[i]);
        const WeldKey key = {std::llround(p.x * 1e6), std::llround(p.y * 1e6),
                             std::llround(p.z * 1e6)};
        const auto [it, inserted] =
            weld_map.try_emplace(key, static_cast<std::uint32_t>(weld_rest.size()));
        if (inserted) {
            weld_rest.push_back(p);
        }
        v_to_weld[i] = it->second;
    }
    const std::size_t wcount = weld_rest.size();

    std::map<std::pair<std::uint32_t, std::uint32_t>, double> cot_weights;
    const auto add_cot = [&](std::uint32_t i, std::uint32_t j, Vec3d pi, Vec3d pj, Vec3d pk) {
        if (i == j) {
            return;
        }
        const Vec3d e1 = pi - pk;
        const Vec3d e2 = pj - pk;
        const double area2 = norm3(cross3(e1, e2));
        double cot = 0.0;
        if (area2 > 1e-12) {
            cot = std::clamp(dot3(e1, e2) / area2, 1e-3, 1e3);
        } else {
            cot = 1e-3;
        }
        const auto key = std::make_pair(std::min(i, j), std::max(i, j));
        cot_weights[key] += 0.5 * cot;
    };
    for (std::size_t t = 0; t + 2 < skin.indices.size(); t += 3) {
        const std::uint32_t a = v_to_weld[skin.indices[t + 0]];
        const std::uint32_t b = v_to_weld[skin.indices[t + 1]];
        const std::uint32_t c = v_to_weld[skin.indices[t + 2]];
        if (a == b || b == c || c == a) {
            continue;
        }
        add_cot(a, b, weld_rest[a], weld_rest[b], weld_rest[c]);
        add_cot(b, c, weld_rest[b], weld_rest[c], weld_rest[a]);
        add_cot(c, a, weld_rest[c], weld_rest[a], weld_rest[b]);
    }

    std::vector<std::vector<std::pair<std::uint32_t, double>>> lap_rows(wcount);
    std::vector<double> w_sum(wcount, 0.0);
    for (const auto& [edge, weight] : cot_weights) {
        const double cw = std::max(1e-4, weight);
        w_sum[edge.first] += cw;
        w_sum[edge.second] += cw;
    }
    for (std::size_t u = 0; u < wcount; ++u) {
        if (w_sum[u] > 1e-12) {
            lap_rows[u].emplace_back(static_cast<std::uint32_t>(u), 1.0);
        }
    }
    for (const auto& [edge, weight] : cot_weights) {
        const double cw = std::max(1e-4, weight);
        if (w_sum[edge.first] > 1e-12) {
            lap_rows[edge.first].emplace_back(edge.second, -cw / w_sum[edge.first]);
        }
        if (w_sum[edge.second] > 1e-12) {
            lap_rows[edge.second].emplace_back(edge.first, -cw / w_sum[edge.second]);
        }
    }

    std::vector<std::map<std::uint32_t, double>> ltl(wcount);
    for (std::size_t r = 0; r < wcount; ++r) {
        const auto& row = lap_rows[r];
        for (const auto& [ca, va] : row) {
            for (const auto& [cb, vb] : row) {
                ltl[ca][cb] += va * vb;
            }
        }
    }

    SparseMatrix a_mat;
    a_mat.size = static_cast<int>(wcount);
    a_mat.row_start.resize(wcount + 1, 0);
    std::vector<std::size_t> diag_slot(wcount, 0);
    for (std::size_t r = 0; r < wcount; ++r) {
        ltl[r].try_emplace(static_cast<std::uint32_t>(r), 0.0);
        a_mat.row_start[r] = static_cast<int>(a_mat.columns.size());
        for (const auto& [c, val] : ltl[r]) {
            if (c == r) {
                diag_slot[r] = a_mat.columns.size();
            }
            a_mat.columns.push_back(static_cast<int>(c));
            a_mat.values.push_back(val);
        }
    }
    a_mat.row_start[wcount] = static_cast<int>(a_mat.columns.size());
    const std::vector<double> ltl_values = a_mat.values;

    std::vector<double> dx(wcount, 0.0);
    std::vector<double> dy(wcount, 0.0);
    std::vector<double> dz(wcount, 0.0);
    std::vector<double> bx(wcount, 0.0);
    std::vector<double> by(wcount, 0.0);
    std::vector<double> bz(wcount, 0.0);
    std::vector<std::uint8_t> unfitted_weld(wcount, 0);

    Refinement out;
    out.round_mean_mm.reserve(static_cast<std::size_t>(rounds));

    double lambda = 10.0;
    for (int r = 0; r < rounds; ++r) {
        const double lam = std::max(0.3, lambda);
        for (std::size_t k = 0; k < a_mat.values.size(); ++k) {
            a_mat.values[k] = lam * ltl_values[k];
        }

        std::fill(unfitted_weld.begin(), unfitted_weld.end(), std::uint8_t{0});
        for (std::size_t u = 0; u < wcount; ++u) {
            const Vec3 cur =
                to_r({weld_rest[u].x + dx[u], weld_rest[u].y + dy[u], weld_rest[u].z + dz[u]});
            const auto hit = scan_tree.closest(cur, 0.005);
            if (!hit || hit->distance > 0.005) {
                unfitted_weld[u] = 1;
                a_mat.values[diag_slot[u]] += 1e6;
                bx[u] = 0.0;
                by[u] = 0.0;
                bz[u] = 0.0;
            } else {
                const Vec3d target = to_d(hit->point) - weld_rest[u];
                a_mat.values[diag_slot[u]] += 1.0;
                bx[u] = target.x;
                by[u] = target.y;
                bz[u] = target.z;
            }
        }

        conjugate_gradient(a_mat, bx, dx, 200);
        conjugate_gradient(a_mat, by, dy, 200);
        conjugate_gradient(a_mat, bz, dz, 200);

        for (std::size_t u = 0; u < wcount; ++u) {
            if (unfitted_weld[u] != 0) {
                dx[u] = 0.0;
                dy[u] = 0.0;
                dz[u] = 0.0;
            }
        }

        std::vector<double> dists;
        dists.reserve(wcount);
        for (std::size_t u = 0; u < wcount; ++u) {
            if (unfitted_weld[u] != 0) {
                continue;
            }
            const Vec3 moved =
                to_r({weld_rest[u].x + dx[u], weld_rest[u].y + dy[u], weld_rest[u].z + dz[u]});
            const auto hit = scan_tree.closest(moved);
            if (hit) {
                dists.push_back(hit->distance * 1000.0);
            }
        }
        const double mean_mm =
            dists.empty() ? 0.0 : (ordered_sum(dists) / static_cast<double>(dists.size()));
        out.round_mean_mm.push_back(mean_mm);
        lambda *= 0.5;
    }

    out.offsets.assign(total_verts, Vec3{});
    for (std::size_t v = 0; v < vcount; ++v) {
        const std::uint32_t u = v_to_weld[v];
        if (unfitted_weld[u] != 0) {
            out.unfitted.push_back(static_cast<std::uint32_t>(v));
        } else {
            out.offsets[v] = to_r({dx[u], dy[u], dz[u]});
        }
    }
    return out;
}

}
