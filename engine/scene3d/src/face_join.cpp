#include "slash/scene3d/face_join.hpp"

#include "slash/core/json.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
#include "slash/scene3d/eye.hpp"
#include "slash/scene3d/face_sliders.hpp"
#include "slash/scene3d/surface_tree.hpp"
#include "slash/world/face.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>
#include <xatlas.h>

namespace slash::scene3d {
namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 13> kSurfaceNames = {
    "skin",  "eye_left",  "eye_right",     "teeth_upper", "teeth_lower", "gums",       "tongue",
    "mouth", "tear_film", "eye_occlusion", "lash_strip",  "iris_left",   "iris_right",
};

constexpr std::array<std::string_view, 4> kExtraExpressions = {
    "cheekRaiserLeft",
    "cheekRaiserRight",
    "pupilDilateLeft",
    "pupilDilateRight",
};

constexpr std::array<std::string_view, 5> kHeadBones = {
    "Neck", "Head", "Jaw", "LeftEye", "RightEye",
};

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
Vec3 from_d_canonical(Vec3d v) {
    return {static_cast<real_t>(static_cast<float>(v.x)),
            static_cast<real_t>(static_cast<float>(v.y)),
            static_cast<real_t>(static_cast<float>(v.z))};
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
Vec3d cross_d(Vec3d a, Vec3d b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}
double len_d(Vec3d v) {
    return std::sqrt(dot_d(v, v));
}
Vec3d norm_d(Vec3d v) {
    const double l = len_d(v);
    return l > 1e-12 ? (v * (1.0 / l)) : Vec3d{0.0, 0.0, 1.0};
}

std::string to_lower_ascii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

std::uint64_t splitmix64(std::uint64_t x) noexcept {
    x += 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27U)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31U);
}

struct ParsedObj {
    std::vector<Vec3> positions;
    std::vector<Vec2> uvs;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<std::array<std::uint32_t, 3>> uv_triangles;
    std::vector<IctPartKind> triangle_parts;
    bool has_part_materials = false;
};

int parse_obj_index(std::string_view token, int count) {
    if (token.empty()) {
        return -1;
    }
    int val = 0;
    bool neg = false;
    std::size_t i = 0;
    if (token[0] == '-') {
        neg = true;
        i = 1;
    }
    for (; i < token.size(); ++i) {
        if (token[i] < '0' || token[i] > '9') {
            break;
        }
        val = (val * 10) + (token[i] - '0');
    }
    if (neg) {
        return count - val;
    }
    return val - 1;
}

IctPartKind classify_ict_material(std::string_view mtl) {
    if (mtl == "M_BackHead") {
        return IctPartKind::BackHead;
    }
    if (mtl == "M_GumsTongue") {
        return IctPartKind::GumsTongue;
    }
    if (mtl == "M_Teeth") {
        return IctPartKind::Teeth;
    }
    if (mtl == "M_ScleraLeft" || mtl == "M_IrisLeft") {
        return IctPartKind::EyeLeft;
    }
    if (mtl == "M_ScleraRight" || mtl == "M_IrisRight") {
        return IctPartKind::EyeRight;
    }
    if (mtl == "M_LacrimalFluid" || mtl == "M_EyeBlend") {
        return IctPartKind::TearFilm;
    }
    if (mtl == "M_EyeOcclusion") {
        return IctPartKind::EyeOcclusion;
    }
    if (mtl == "M_EyeLashes") {
        return IctPartKind::Eyelashes;
    }
    return IctPartKind::Face;
}

Result<ParsedObj> parse_obj_raw(std::string_view text) {
    ParsedObj out;
    IctPartKind current_part = IctPartKind::Face;

    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t eol = text.find('\n', pos);
        std::string_view line =
            eol == std::string_view::npos ? text.substr(pos) : text.substr(pos, eol - pos);
        pos = eol == std::string_view::npos ? text.size() : eol + 1;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.size() < 2 || line[0] == '#') {
            continue;
        }
        if (line[0] == 'v' && line[1] == ' ') {
            std::istringstream iss(std::string(line.substr(2)));
            double x = 0.0;
            double y = 0.0;
            double z = 0.0;
            if (iss >> x >> y >> z) {
                out.positions.push_back(
                    {static_cast<real_t>(x), static_cast<real_t>(y), static_cast<real_t>(z)});
            }
        } else if (line[0] == 'v' && line[1] == 't' && line.size() > 2 && line[2] == ' ') {
            std::istringstream iss(std::string(line.substr(3)));
            double u = 0.0;
            double v = 0.0;
            if (iss >> u >> v) {
                out.uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(v)});
            }
        } else if (line.starts_with("usemtl ")) {
            std::string_view mtl = line.substr(7);
            while (!mtl.empty() && (mtl.front() == ' ' || mtl.front() == '\t')) {
                mtl.remove_prefix(1);
            }
            while (!mtl.empty() && (mtl.back() == ' ' || mtl.back() == '\t')) {
                mtl.remove_suffix(1);
            }
            current_part = classify_ict_material(mtl);
            if (current_part != IctPartKind::Face) {
                out.has_part_materials = true;
            }
        } else if (line[0] == 'f' && line[1] == ' ') {
            std::istringstream iss(std::string(line.substr(2)));
            std::vector<std::uint32_t> face_verts;
            std::vector<std::uint32_t> face_uvs;
            std::string tok;
            while (iss >> tok) {
                const std::size_t slash1 = tok.find('/');
                const std::string_view v_str = slash1 == std::string::npos
                                                   ? std::string_view(tok)
                                                   : std::string_view(tok).substr(0, slash1);
                const int vi = parse_obj_index(v_str, static_cast<int>(out.positions.size()));
                if (vi < 0 || static_cast<std::size_t>(vi) >= out.positions.size()) {
                    continue;
                }
                std::uint32_t uvi = 0U;
                if (slash1 != std::string::npos) {
                    const std::size_t slash2 = tok.find('/', slash1 + 1);
                    const std::string_view vt_str =
                        slash2 == std::string::npos
                            ? std::string_view(tok).substr(slash1 + 1)
                            : std::string_view(tok).substr(slash1 + 1, slash2 - slash1 - 1);
                    const int vti = parse_obj_index(vt_str, static_cast<int>(out.uvs.size()));
                    if (vti >= 0 && static_cast<std::size_t>(vti) < out.uvs.size()) {
                        uvi = static_cast<std::uint32_t>(vti);
                    }
                }
                face_verts.push_back(static_cast<std::uint32_t>(vi));
                face_uvs.push_back(uvi);
            }
            for (std::size_t k = 1; k + 1 < face_verts.size(); ++k) {
                out.triangles.push_back({face_verts[0], face_verts[k], face_verts[k + 1]});
                out.uv_triangles.push_back({face_uvs[0], face_uvs[k], face_uvs[k + 1]});
                out.triangle_parts.push_back(current_part);
            }
        }
    }
    if (out.uvs.empty()) {
        out.uvs.push_back(Vec2{static_cast<real_t>(0), static_cast<real_t>(0)});
    }
    if (out.positions.empty()) {
        return make_error(ErrorCode::InvalidArgument, "OBJ has no vertices");
    }
    return out;
}

struct Similarity {
    std::array<double, 4> q{1.0, 0.0, 0.0, 0.0};
    Vec3d t{};
    double s = 1.0;

    [[nodiscard]] Vec3d rotate(Vec3d p) const {
        const double w = q[0];
        const Vec3d u{q[1], q[2], q[3]};
        const Vec3d uv = cross_d(u, p);
        const Vec3d uuv = cross_d(u, uv);
        return p + (uv * (2.0 * w)) + (uuv * 2.0);
    }

    [[nodiscard]] Vec3d apply_linear(Vec3d v) const { return rotate(v * s); }

    [[nodiscard]] Vec3d apply(Vec3d p) const { return apply_linear(p) + t; }
};

std::array<double, 4> quat_mul(const std::array<double, 4>& a, const std::array<double, 4>& b) {
    std::array<double, 4> out{
        (a[0] * b[0]) - (a[1] * b[1]) - (a[2] * b[2]) - (a[3] * b[3]),
        (a[0] * b[1]) + (a[1] * b[0]) + (a[2] * b[3]) - (a[3] * b[2]),
        (a[0] * b[2]) - (a[1] * b[3]) + (a[2] * b[0]) + (a[3] * b[1]),
        (a[0] * b[3]) + (a[1] * b[2]) - (a[2] * b[1]) + (a[3] * b[0]),
    };
    const double n =
        std::sqrt((out[0] * out[0]) + (out[1] * out[1]) + (out[2] * out[2]) + (out[3] * out[3]));
    if (n > 1e-12) {
        for (double& c : out) {
            c /= n;
        }
    } else {
        out = {1.0, 0.0, 0.0, 0.0};
    }
    return out;
}

Similarity compose_similarity(const Similarity& outer, const Similarity& inner) {
    Similarity out;
    out.q = quat_mul(outer.q, inner.q);
    out.s = outer.s * inner.s;
    out.t = outer.apply(inner.t);
    return out;
}

Similarity fit_similarity_horn(const std::vector<Vec3d>& from, const std::vector<Vec3d>& to) {
    Similarity out;
    const std::size_t n = std::min(from.size(), to.size());
    if (n < 3) {
        return out;
    }
    std::vector<double> fx(n);
    std::vector<double> fy(n);
    std::vector<double> fz(n);
    std::vector<double> tx(n);
    std::vector<double> ty(n);
    std::vector<double> tz(n);
    for (std::size_t i = 0; i < n; ++i) {
        fx[i] = from[i].x;
        fy[i] = from[i].y;
        fz[i] = from[i].z;
        tx[i] = to[i].x;
        ty[i] = to[i].y;
        tz[i] = to[i].z;
    }
    const double inv_n = 1.0 / static_cast<double>(n);
    const Vec3d c_from{ordered_sum(fx) * inv_n, ordered_sum(fy) * inv_n, ordered_sum(fz) * inv_n};
    const Vec3d c_to{ordered_sum(tx) * inv_n, ordered_sum(ty) * inv_n, ordered_sum(tz) * inv_n};

    std::vector<double> ax(n);
    std::vector<double> ay(n);
    std::vector<double> az(n);
    std::vector<double> bx(n);
    std::vector<double> by(n);
    std::vector<double> bz(n);
    for (std::size_t i = 0; i < n; ++i) {
        ax[i] = from[i].x - c_from.x;
        ay[i] = from[i].y - c_from.y;
        az[i] = from[i].z - c_from.z;
        bx[i] = to[i].x - c_to.x;
        by[i] = to[i].y - c_to.y;
        bz[i] = to[i].z - c_to.z;
    }

    const double var_from = ordered_dot(ax, ax) + ordered_dot(ay, ay) + ordered_dot(az, az);
    const double var_to = ordered_dot(bx, bx) + ordered_dot(by, by) + ordered_dot(bz, bz);
    if (var_from <= 1e-18 || var_to <= 1e-18) {
        out.t = c_to - c_from;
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
    out.q = {eig.vectors.at(0, 0), eig.vectors.at(1, 0), eig.vectors.at(2, 0),
             eig.vectors.at(3, 0)};
    const double qn = std::sqrt((out.q[0] * out.q[0]) + (out.q[1] * out.q[1]) +
                                (out.q[2] * out.q[2]) + (out.q[3] * out.q[3]));
    if (qn > 1e-12) {
        for (double& c : out.q) {
            c /= qn;
        }
    } else {
        out.q = {1.0, 0.0, 0.0, 0.0};
    }

    Similarity unit_rot = out;
    unit_rot.s = 1.0;
    unit_rot.t = {};
    std::vector<double> dots(n, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3d ra = unit_rot.rotate({ax[i], ay[i], az[i]});
        dots[i] = dot_d(ra, {bx[i], by[i], bz[i]});
    }
    const double num = ordered_sum(dots);
    out.s = num > 1e-12 ? (num / var_from) : std::sqrt(var_to / var_from);
    unit_rot.s = out.s;
    out.t = c_to - unit_rot.apply_linear(c_from);
    return out;
}

std::vector<std::vector<std::uint32_t>>
extract_boundary_loops(const std::vector<std::array<std::uint32_t, 3>>& tris) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edge_counts;
    for (const auto& t : tris) {
        edge_counts[{t[0], t[1]}] += 1;
        edge_counts[{t[1], t[2]}] += 1;
        edge_counts[{t[2], t[0]}] += 1;
    }
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> next_map;
    for (const auto& [edge, cnt] : edge_counts) {
        if (cnt == 1 && edge_counts.find({edge.second, edge.first}) == edge_counts.end()) {
            next_map[edge.first].push_back(edge.second);
        }
    }
    for (auto& [u, nbrs] : next_map) {
        std::ranges::sort(nbrs);
    }
    std::set<std::uint32_t> visited;
    std::vector<std::vector<std::uint32_t>> loops;
    std::vector<std::uint32_t> keys;
    keys.reserve(next_map.size());
    for (const auto& [k, _] : next_map) {
        keys.push_back(k);
    }
    std::ranges::sort(keys);
    for (const std::uint32_t start : keys) {
        if (visited.contains(start)) {
            continue;
        }
        std::vector<std::uint32_t> loop;
        std::uint32_t cur = start;
        while (!visited.contains(cur)) {
            visited.insert(cur);
            loop.push_back(cur);
            const auto it = next_map.find(cur);
            if (it == next_map.end() || it->second.empty()) {
                break;
            }
            std::uint32_t chosen = it->second[0];
            for (const std::uint32_t cand : it->second) {
                if (!visited.contains(cand)) {
                    chosen = cand;
                    break;
                }
            }
            cur = chosen;
        }
        if (loop.size() >= 3) {
            loops.push_back(std::move(loop));
        }
    }
    std::ranges::sort(loops, [](const auto& a, const auto& b) {
        if (a.size() != b.size()) {
            return a.size() > b.size();
        }
        return a.front() < b.front();
    });
    return loops;
}

double signed_area_xy(const std::vector<std::uint32_t>& loop, const std::vector<Vec3d>& pts) {
    double area = 0.0;
    const std::size_t n = loop.size();
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3d& a = pts[loop[i]];
        const Vec3d& b = pts[loop[(i + 1) % n]];
        area += (a.x * b.y) - (b.x * a.y);
    }
    return 0.5 * area;
}

bool point_in_poly_xy(double px, double py, const std::vector<std::pair<double, double>>& poly) {
    bool inside = false;
    const std::size_t n = poly.size();
    for (std::size_t i = 0, j = n - 1; i < n; j = i++) {
        const double xi = poly[i].first;
        const double yi = poly[i].second;
        const double xj = poly[j].first;
        const double yj = poly[j].second;
        const bool intersect =
            ((yi > py) != (yj > py)) && (px < ((xj - xi) * (py - yi) / (yj - yi)) + xi);
        if (intersect) {
            inside = !inside;
        }
    }
    return inside;
}

double tri_min_angle_d(Vec3d a, Vec3d b, Vec3d c) {
    const auto ang = [](Vec3d u, Vec3d v) {
        const double lu = len_d(u);
        const double lv = len_d(v);
        if (lu <= 1e-12 || lv <= 1e-12) {
            return 0.0;
        }
        const double cos_a = std::clamp(dot_d(u, v) / (lu * lv), -1.0, 1.0);
        const double sin_a = std::sqrt(std::max(0.0, 1.0 - (cos_a * cos_a)));
        return static_cast<double>(
                   slash::atan2(static_cast<float>(sin_a), static_cast<float>(cos_a))) *
               (180.0 / std::numbers::pi);
    };
    return std::min({ang(b - a, c - a), ang(a - b, c - b), ang(a - c, b - c)});
}

struct BandTriUv {
    std::array<double, 3> s{};
    std::array<double, 3> t{};
};

void zip_loops_dp(const std::vector<std::uint32_t>& loop_a,
                  const std::vector<std::uint32_t>& loop_b, const std::vector<double>& arc_a,
                  const std::vector<double>& arc_b, double t0, double t1,
                  const std::vector<Vec3d>& pts, Vec3d center,
                  std::vector<std::array<std::uint32_t, 3>>& out_tris,
                  std::vector<BandTriUv>& out_uvs) {
    const std::size_t na = loop_a.size();
    const std::size_t nb = loop_b.size();
    if (na == 0 || nb == 0) {
        return;
    }
    const std::size_t cols = nb + 1;
    std::vector<double> dp((na + 1) * cols, -1.0);
    std::vector<double> dp_len((na + 1) * cols, std::numeric_limits<double>::infinity());
    std::vector<std::uint8_t> choice((na + 1) * cols, 0);

    dp[0] = 180.0;
    dp_len[0] = 0.0;

    const auto tri_score = [&](std::uint32_t p0, std::uint32_t p1, std::uint32_t p2) {
        const Vec3d& a = pts[p0];
        const Vec3d& b = pts[p1];
        const Vec3d& c = pts[p2];
        const Vec3d fn = cross_d(b - a, c - a);
        const Vec3d mid = (a + b + c) * (1.0 / 3.0);
        const double ang = tri_min_angle_d(a, b, c);
        if (dot_d(fn, mid - center) <= 0.0) {
            return ang * 0.01;
        }
        return ang;
    };

    for (std::size_t i = 0; i <= na; ++i) {
        for (std::size_t j = 0; j <= nb; ++j) {
            const std::size_t idx = (i * cols) + j;
            if (dp[idx] < 0.0) {
                continue;
            }
            const std::uint32_t ui = loop_a[i % na];
            const std::uint32_t vj = loop_b[j % nb];
            if (i < na) {
                const std::uint32_t ui1 = loop_a[(i + 1) % na];
                const double cand = std::min(dp[idx], tri_score(ui1, ui, vj));
                const double cand_len = dp_len[idx] + len_d(pts[ui1] - pts[vj]);
                const std::size_t nxt = ((i + 1) * cols) + j;
                if (cand > dp[nxt] + 1e-9 ||
                    (std::abs(cand - dp[nxt]) <= 1e-9 && cand_len < dp_len[nxt])) {
                    dp[nxt] = cand;
                    dp_len[nxt] = cand_len;
                    choice[nxt] = 1;
                }
            }
            if (j < nb) {
                const std::uint32_t vj1 = loop_b[(j + 1) % nb];
                const double cand = std::min(dp[idx], tri_score(ui, vj, vj1));
                const double cand_len = dp_len[idx] + len_d(pts[ui] - pts[vj1]);
                const std::size_t nxt = (i * cols) + (j + 1);
                if (cand > dp[nxt] + 1e-9 ||
                    (std::abs(cand - dp[nxt]) <= 1e-9 && cand_len < dp_len[nxt])) {
                    dp[nxt] = cand;
                    dp_len[nxt] = cand_len;
                    choice[nxt] = 2;
                }
            }
        }
    }

    std::vector<std::uint8_t> steps;
    steps.reserve(na + nb);
    std::size_t ci = na;
    std::size_t cj = nb;
    while (ci > 0 || cj > 0) {
        const std::uint8_t ch = choice[(ci * cols) + cj];
        if (ch == 1 || cj == 0) {
            steps.push_back(1);
            --ci;
        } else {
            steps.push_back(2);
            --cj;
        }
    }
    std::ranges::reverse(steps);
    std::size_t i = 0;
    std::size_t j = 0;
    for (const std::uint8_t step : steps) {
        const std::uint32_t ui = loop_a[i % na];
        const std::uint32_t ui1 = loop_a[(i + 1) % na];
        const std::uint32_t vj = loop_b[j % nb];
        const std::uint32_t vj1 = loop_b[(j + 1) % nb];
        if (step == 1) {
            out_tris.push_back({ui1, ui, vj});
            out_uvs.push_back({{arc_a[i + 1], arc_a[i], arc_b[j]}, {t0, t0, t1}});
            ++i;
        } else {
            out_tris.push_back({ui, vj, vj1});
            out_uvs.push_back({{arc_a[i], arc_b[j], arc_b[j + 1]}, {t0, t1, t1}});
            ++j;
        }
    }
}

std::vector<double> build_monotone_loop_map(const std::vector<std::uint32_t>& loop_a,
                                            const std::vector<double>& arc_a,
                                            const std::vector<std::uint32_t>& loop_b,
                                            const std::vector<double>& arc_b,
                                            const std::vector<Vec3d>& pts) {
    const std::size_t na = loop_a.size();
    const std::size_t nb = loop_b.size();
    std::vector<double> u_map(na, 0.0);
    if (na == 0 || nb == 0) {
        return u_map;
    }
    for (std::size_t k = 0; k < na; ++k) {
        const Vec3d& p = pts[loop_a[k]];
        double best_d2 = std::numeric_limits<double>::infinity();
        double best_u = arc_a[k];
        for (std::size_t j = 0; j < nb; ++j) {
            const Vec3d& a = pts[loop_b[j]];
            const Vec3d& b = pts[loop_b[(j + 1) % nb]];
            const Vec3d ab = b - a;
            const double denom = dot_d(ab, ab);
            const double t = denom > 1e-12 ? std::clamp(dot_d(p - a, ab) / denom, 0.0, 1.0) : 0.0;
            const Vec3d q = a + (ab * t);
            const Vec3d diff = p - q;
            const double d2 = dot_d(diff, diff);
            if (d2 < best_d2) {
                best_d2 = d2;
                best_u = arc_b[j] + (t * (arc_b[j + 1] - arc_b[j]));
            }
        }
        double unwrapped = best_u;
        double best_delta = std::abs(unwrapped - arc_a[k]);
        for (const double shift : {-1.0, 1.0}) {
            const double cand = best_u + shift;
            if (std::abs(cand - arc_a[k]) < best_delta) {
                best_delta = std::abs(cand - arc_a[k]);
                unwrapped = cand;
            }
        }
        u_map[k] = std::clamp(unwrapped, arc_a[k] - 0.12, arc_a[k] + 0.12);
    }
    for (int pass = 0; pass < 12; ++pass) {
        std::vector<double> next(na, 0.0);
        for (std::size_t k = 0; k < na; ++k) {
            const double prev = k == 0 ? (u_map[na - 1] - 1.0) : u_map[k - 1];
            const double curr = u_map[k];
            const double nxt = k + 1 == na ? (u_map[0] + 1.0) : u_map[k + 1];
            next[k] = (0.25 * prev) + (0.5 * curr) + (0.25 * nxt);
        }
        u_map = std::move(next);
    }
    const double min_step = 0.25 / static_cast<double>(na);
    for (std::size_t k = 1; k < na; ++k) {
        if (u_map[k] < u_map[k - 1] + min_step) {
            u_map[k] = u_map[k - 1] + min_step;
        }
    }
    const double span = (u_map.back() - u_map.front()) + min_step;
    if (span > 1e-9) {
        const double base_u = u_map.front();
        const double scale = (1.0 - min_step) / std::max(span - min_step, 1e-9);
        for (double& v : u_map) {
            v = base_u + ((v - base_u) * scale);
        }
    }
    return u_map;
}

double eval_monotone_loop_map(const std::vector<double>& arc_a, const std::vector<double>& u_map,
                              double s) {
    const std::size_t na = u_map.size();
    if (na == 0) {
        return s;
    }
    const double sc = std::clamp(s, 0.0, 1.0);
    for (std::size_t k = 0; k < na; ++k) {
        if (sc <= arc_a[k + 1] || k + 1 == na) {
            const double span = arc_a[k + 1] - arc_a[k];
            const double t = span > 1e-12 ? std::clamp((sc - arc_a[k]) / span, 0.0, 1.0) : 0.0;
            const double u0 = u_map[k];
            const double u1 = (k + 1 == na) ? (u_map[0] + 1.0) : u_map[k + 1];
            double out = u0 + (t * (u1 - u0));
            out = out - std::floor(out);
            return out;
        }
    }
    return u_map[0] - std::floor(u_map[0]);
}

void relax_skinny_band_vertices(const std::vector<std::uint32_t>& band,
                                const std::set<std::uint32_t>& fixed_border,
                                const std::vector<std::vector<std::uint32_t>>& adj,
                                const std::vector<std::vector<std::size_t>>& v_tris,
                                const std::vector<std::array<std::uint32_t, 3>>& triangles,
                                const std::vector<Vec3d>& ref_normals, std::vector<Vec3d>& pts) {
    const auto min_ang_at = [&](std::uint32_t v, Vec3d pos_v, std::size_t& worst_ti) {
        double worst = 180.0;
        worst_ti = 0;
        for (const std::size_t ti : v_tris[v]) {
            const auto& t = triangles[ti];
            const Vec3d p0 = t[0] == v ? pos_v : pts[t[0]];
            const Vec3d p1 = t[1] == v ? pos_v : pts[t[1]];
            const Vec3d p2 = t[2] == v ? pos_v : pts[t[2]];
            const Vec3d fn = cross_d(p1 - p0, p2 - p0);
            if (dot_d(fn, ref_normals[ti]) <= 0.0) {
                return -1.0;
            }
            const double ang = tri_min_angle_d(p0, p1, p2);
            if (ang < worst) {
                worst = ang;
                worst_ti = ti;
            }
        }
        return worst;
    };

    for (int iter = 0; iter < 40; ++iter) {
        bool any_improved = false;
        for (const std::uint32_t v : band) {
            if (fixed_border.contains(v) || adj[v].empty() || v_tris[v].empty()) {
                continue;
            }
            std::size_t worst_ti = 0;
            const double cur_ang = min_ang_at(v, pts[v], worst_ti);
            if (cur_ang >= 15.0) {
                continue;
            }
            Vec3d avg{};
            for (const std::uint32_t nb : adj[v]) {
                avg = avg + pts[nb];
            }
            avg = avg * (1.0 / static_cast<double>(adj[v].size()));

            const auto& wt = triangles[worst_ti];
            std::uint32_t oa = wt[0];
            std::uint32_t ob = wt[1];
            if (wt[0] == v) {
                oa = wt[1];
                ob = wt[2];
            } else if (wt[1] == v) {
                oa = wt[2];
                ob = wt[0];
            }
            const Vec3d& pa = pts[oa];
            const Vec3d& pb = pts[ob];
            const Vec3d ab = pb - pa;
            const double ab_len = len_d(ab);
            const Vec3d mid_ab = (pa + pb) * 0.5;
            const Vec3d tn = norm_d(cross_d(pa - pts[v], pb - pts[v]));
            const Vec3d perp = ab_len > 1e-9 ? norm_d(cross_d(tn, ab)) : Vec3d{};
            const double step_len = std::clamp(ab_len * 0.35, 0.001, 0.006);

            const std::array<Vec3d, 5> dirs = {
                avg - pts[v],
                mid_ab - pts[v],
                perp * step_len,
                perp * (-step_len),
                norm_d(pts[v] - mid_ab) * step_len,
            };
            Vec3d best_p = pts[v];
            double best_a = cur_ang;
            for (const Vec3d& d : dirs) {
                for (const double alpha : {1.0, 0.5, 0.25, 0.1}) {
                    const Vec3d cand = pts[v] + (d * alpha);
                    std::size_t dummy = 0;
                    const double ca = min_ang_at(v, cand, dummy);
                    if (ca > best_a + 1e-6) {
                        best_a = ca;
                        best_p = cand;
                    }
                }
            }
            if (best_a > cur_ang + 1e-6) {
                pts[v] = best_p;
                any_improved = true;
            }
        }
        if (!any_improved) {
            break;
        }
    }
}

std::vector<double> cumulative_arc(const std::vector<std::uint32_t>& loop,
                                   const std::vector<Vec3d>& pts) {
    const std::size_t n = loop.size();
    std::vector<double> s(n + 1, 0.0);
    for (std::size_t i = 0; i < n; ++i) {
        s[i + 1] = s[i] + len_d(pts[loop[(i + 1) % n]] - pts[loop[i]]);
    }
    const double total = s.back();
    if (total > 1e-12) {
        for (double& v : s) {
            v /= total;
        }
    }
    return s;
}

struct WeldedMesh {
    std::vector<Vec3d> positions;
    std::vector<std::array<std::uint32_t, 3>> triangles;
    std::vector<std::array<std::uint32_t, 3>> orig_corners;
    std::vector<std::uint32_t> orig_vertex;
};

WeldedMesh weld_surface(const ModelSurface& surf) {
    WeldedMesh out;
    struct Key {
        std::int64_t x = 0;
        std::int64_t y = 0;
        std::int64_t z = 0;
        auto operator<=>(const Key&) const = default;
    };
    std::map<Key, std::uint32_t> table;
    std::vector<std::uint32_t> remap(surf.vertices.size(), 0);
    for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
        const auto& p = surf.vertices[i].position;
        const Key key{std::llround(static_cast<double>(p[0]) * 1e5),
                      std::llround(static_cast<double>(p[1]) * 1e5),
                      std::llround(static_cast<double>(p[2]) * 1e5)};
        const auto [it, inserted] =
            table.emplace(key, static_cast<std::uint32_t>(out.positions.size()));
        if (inserted) {
            out.positions.push_back(
                {static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2])});
            out.orig_vertex.push_back(static_cast<std::uint32_t>(i));
        }
        remap[i] = it->second;
    }
    for (std::size_t i = 0; i + 2 < surf.indices.size(); i += 3) {
        const std::uint32_t oa = surf.indices[i + 0];
        const std::uint32_t ob = surf.indices[i + 1];
        const std::uint32_t oc = surf.indices[i + 2];
        const std::uint32_t a = remap[oa];
        const std::uint32_t b = remap[ob];
        const std::uint32_t c = remap[oc];
        if (a != b && b != c && c != a) {
            out.triangles.push_back({a, b, c});
            out.orig_corners.push_back({oa, ob, oc});
        }
    }
    return out;
}

render::Vertex3D make_vertex_rgba(Vec3d pos, Vec3d normal, Vec2 uv,
                                  std::array<std::uint8_t, 4> rgba = {255, 255, 255, 255}) {
    render::Vertex3D v{};
    v.position = {static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(pos.z)};
    const Vec3d n = norm_d(normal);
    v.normal = {static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z)};
    v.uv = {to_float(uv.x), to_float(uv.y)};
    v.tangent = {1.0F, 0.0F, 0.0F, 1.0F};
    v.rgba = rgba;
    return v;
}

ModelSurface make_ellipsoid_part(Vec3d center, Vec3d radii, int material, int stacks, int slices,
                                 std::uint16_t bone_index) {
    ModelSurface out;
    out.material = material;
    constexpr float kPi = std::numbers::pi_v<float>;
    for (int i = 0; i <= stacks; ++i) {
        const float v = static_cast<float>(i) / static_cast<float>(stacks);
        const Vec2f phi = cos_sin(v * kPi);
        for (int j = 0; j <= slices; ++j) {
            const float u = static_cast<float>(j) / static_cast<float>(slices);
            const Vec2f theta = cos_sin(u * 2.0F * kPi);
            const Vec3d dir{static_cast<double>(phi.y * theta.x), static_cast<double>(phi.x),
                            static_cast<double>(phi.y * theta.y)};
            const Vec3d pos{center.x + (dir.x * radii.x), center.y + (dir.y * radii.y),
                            center.z + (dir.z * radii.z)};
            out.vertices.push_back(
                make_vertex_rgba(pos, dir, Vec2{static_cast<real_t>(u), static_cast<real_t>(v)}));
            VertexWeights vw{};
            vw.joints[0] = bone_index;
            vw.weights[0] = 1.0F;
            out.weights.push_back(vw);
        }
    }
    const auto row = static_cast<std::uint32_t>(slices + 1);
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            const auto a = (static_cast<std::uint32_t>(i) * row) + static_cast<std::uint32_t>(j);
            const std::uint32_t b = a + row;
            out.indices.push_back(a);
            out.indices.push_back(b);
            out.indices.push_back(a + 1U);
            out.indices.push_back(a + 1U);
            out.indices.push_back(b);
            out.indices.push_back(b + 1U);
        }
    }
    return out;
}

void append_surface(ModelSurface& dst, const ModelSurface& src) {
    const auto base = static_cast<std::uint32_t>(dst.vertices.size());
    dst.vertices.insert(dst.vertices.end(), src.vertices.begin(), src.vertices.end());
    dst.weights.insert(dst.weights.end(), src.weights.begin(), src.weights.end());
    for (const std::uint32_t idx : src.indices) {
        dst.indices.push_back(base + idx);
    }
}

std::string normalize_expression_name(std::string_view raw) {
    std::string name(raw);
    if (name.starts_with("expression_")) {
        name = name.substr(11);
    }
    if (name.size() >= 2 && name.substr(name.size() - 2) == "_L") {
        name = name.substr(0, name.size() - 2) + "Left";
    } else if (name.size() >= 2 && name.substr(name.size() - 2) == "_R") {
        name = name.substr(0, name.size() - 2) + "Right";
    }
    if (name == "browInnerUpLeft" || name == "browInnerUpRight") {
        return "browInnerUp";
    }
    if (name == "cheekPuffLeft" || name == "cheekPuffRight") {
        return "cheekPuff";
    }
    if (name == "PupilDilateLeft") {
        return "pupilDilateLeft";
    }
    if (name == "PupilDilateRight") {
        return "pupilDilateRight";
    }
    return name;
}

int match_direct_bone_name(std::string_view name) {
    const std::string lower = to_lower_ascii(name);
    if (lower.find("eye") != std::string::npos) {
        if (lower.find("left") != std::string::npos || lower.find("_l") != std::string::npos ||
            lower.starts_with("l_")) {
            return 3;
        }
        if (lower.find("right") != std::string::npos || lower.find("_r") != std::string::npos ||
            lower.starts_with("r_")) {
            return 4;
        }
    }
    if (lower.find("jaw") != std::string::npos || lower.find("chin") != std::string::npos ||
        lower.find("tongue") != std::string::npos || lower.find("teeth") != std::string::npos) {
        return 2;
    }
    if (lower.find("head") != std::string::npos) {
        return 1;
    }
    if (lower.find("neck") != std::string::npos || lower.find("spine") != std::string::npos ||
        lower.find("chest") != std::string::npos || lower.find("clav") != std::string::npos) {
        return 0;
    }
    return -1;
}

std::uint16_t resolve_node_to_head_bone(const Model& model, std::size_t node_idx) {
    int cur = static_cast<int>(node_idx);
    int guard = 0;
    while (cur >= 0 && static_cast<std::size_t>(cur) < model.nodes.size() && guard < 128) {
        const int direct = match_direct_bone_name(model.nodes[static_cast<std::size_t>(cur)].name);
        if (direct >= 0) {
            return static_cast<std::uint16_t>(direct);
        }
        cur = model.nodes[static_cast<std::size_t>(cur)].parent;
        ++guard;
    }
    return 1U;
}

bool is_head_or_neck_descendant(const Model& model, std::size_t node_idx) {
    int cur = static_cast<int>(node_idx);
    int guard = 0;
    while (cur >= 0 && static_cast<std::size_t>(cur) < model.nodes.size() && guard < 128) {
        const std::string lower = to_lower_ascii(model.nodes[static_cast<std::size_t>(cur)].name);
        if (lower.find("neck") != std::string::npos || lower.find("head") != std::string::npos ||
            lower.find("jaw") != std::string::npos || lower.find("eye") != std::string::npos) {
            return true;
        }
        cur = model.nodes[static_cast<std::size_t>(cur)].parent;
        ++guard;
    }
    return false;
}

Vec3d affine_apply_pos(const world::Affine3D& a, Vec3d p) {
    return {
        (static_cast<double>(a.x.x) * p.x) + (static_cast<double>(a.y.x) * p.y) +
            (static_cast<double>(a.z.x) * p.z) + static_cast<double>(a.origin.x),
        (static_cast<double>(a.x.y) * p.x) + (static_cast<double>(a.y.y) * p.y) +
            (static_cast<double>(a.z.y) * p.z) + static_cast<double>(a.origin.y),
        (static_cast<double>(a.x.z) * p.x) + (static_cast<double>(a.y.z) * p.y) +
            (static_cast<double>(a.z.z) * p.z) + static_cast<double>(a.origin.z),
    };
}

Vec3d affine_apply_vec(const world::Affine3D& a, Vec3d v) {
    return {
        (static_cast<double>(a.x.x) * v.x) + (static_cast<double>(a.y.x) * v.y) +
            (static_cast<double>(a.z.x) * v.z),
        (static_cast<double>(a.x.y) * v.x) + (static_cast<double>(a.y.y) * v.y) +
            (static_cast<double>(a.z.y) * v.z),
        (static_cast<double>(a.x.z) * v.x) + (static_cast<double>(a.y.z) * v.y) +
            (static_cast<double>(a.z.z) * v.z),
    };
}

Vec3d quat_rotate_xyzw(const std::array<double, 4>& q, Vec3d p) {
    const double w = q[3];
    const Vec3d u{q[0], q[1], q[2]};
    const Vec3d uv = cross_d(u, p);
    const Vec3d uuv = cross_d(u, uv);
    return p + (uv * (2.0 * w)) + (uuv * 2.0);
}

std::vector<Vec3d> compute_node_world_positions(const Model& model) {
    struct WorldXform {
        Vec3d pos{};
        std::array<double, 4> rot{0.0, 0.0, 0.0, 1.0};
        Vec3d scale{1.0, 1.0, 1.0};
        bool done = false;
    };
    const auto qmul_xyzw = [](const std::array<double, 4>& a,
                              const std::array<double, 4>& b) -> std::array<double, 4> {
        return {
            (a[3] * b[0]) + (a[0] * b[3]) + (a[1] * b[2]) - (a[2] * b[1]),
            (a[3] * b[1]) - (a[0] * b[2]) + (a[1] * b[3]) + (a[2] * b[0]),
            (a[3] * b[2]) + (a[0] * b[1]) - (a[1] * b[0]) + (a[2] * b[3]),
            (a[3] * b[3]) - (a[0] * b[0]) - (a[1] * b[1]) - (a[2] * b[2]),
        };
    };
    std::vector<WorldXform> cache(model.nodes.size());
    const auto eval = [&](auto&& self, std::size_t idx, int depth) -> const WorldXform& {
        if (cache[idx].done || depth > 128) {
            return cache[idx];
        }
        const ModelNode& nd = model.nodes[idx];
        WorldXform local;
        local.pos = to_d(nd.position);
        local.rot = {static_cast<double>(nd.rotation.x), static_cast<double>(nd.rotation.y),
                     static_cast<double>(nd.rotation.z), static_cast<double>(nd.rotation.w)};
        local.scale = to_d(nd.scale);
        if (nd.parent >= 0 && static_cast<std::size_t>(nd.parent) < model.nodes.size()) {
            const WorldXform& p = self(self, static_cast<std::size_t>(nd.parent), depth + 1);
            const Vec3d scaled{local.pos.x * p.scale.x, local.pos.y * p.scale.y,
                               local.pos.z * p.scale.z};
            cache[idx].pos = p.pos + quat_rotate_xyzw(p.rot, scaled);
            cache[idx].rot = qmul_xyzw(p.rot, local.rot);
            cache[idx].scale = {p.scale.x * local.scale.x, p.scale.y * local.scale.y,
                                p.scale.z * local.scale.z};
        } else {
            cache[idx] = local;
        }
        cache[idx].done = true;
        return cache[idx];
    };
    std::vector<Vec3d> out(model.nodes.size());
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        out[i] = eval(eval, i, 0).pos;
    }
    return out;
}

std::vector<Vec3d> harmonic_extend(const std::vector<Vec3d>& pts,
                                   const std::vector<std::array<std::uint32_t, 3>>& triangles,
                                   std::size_t n_verts, const std::vector<bool>& pinned,
                                   const std::vector<Vec3d>& values, int iterations,
                                   jobs::Pool* pool) {
    std::vector<std::vector<std::uint32_t>> adj(n_verts);
    for (const auto& t : triangles) {
        adj[t[0]].push_back(t[1]);
        adj[t[0]].push_back(t[2]);
        adj[t[1]].push_back(t[0]);
        adj[t[1]].push_back(t[2]);
        adj[t[2]].push_back(t[0]);
        adj[t[2]].push_back(t[1]);
    }
    for (auto& nbrs : adj) {
        std::ranges::sort(nbrs);
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
    }

    std::vector<int> free_id(n_verts, -1);
    std::vector<std::uint32_t> free_verts;
    for (std::size_t i = 0; i < n_verts; ++i) {
        if (!pinned[i]) {
            free_id[i] = static_cast<int>(free_verts.size());
            free_verts.push_back(static_cast<std::uint32_t>(i));
        }
    }
    std::vector<Vec3d> out = values;
    if (free_verts.empty()) {
        return out;
    }

    const auto nf = static_cast<int>(free_verts.size());
    SparseMatrix mat;
    mat.size = nf;
    mat.row_start.resize(free_verts.size() + 1, 0);
    std::array<std::vector<double>, 3> rhs = {
        std::vector<double>(free_verts.size(), 0.0),
        std::vector<double>(free_verts.size(), 0.0),
        std::vector<double>(free_verts.size(), 0.0),
    };

    for (std::size_t r = 0; r < free_verts.size(); ++r) {
        const std::uint32_t v = free_verts[r];
        mat.row_start[r] = static_cast<int>(mat.columns.size());
        std::vector<std::pair<int, double>> row_entries;
        double diag = 0.0;
        for (const std::uint32_t nb : adj[v]) {
            const double w = 1.0 / std::max(1e-4, len_d(pts[v] - pts[nb]));
            diag += w;
            if (free_id[nb] >= 0) {
                row_entries.emplace_back(free_id[nb], -w);
            } else {
                rhs[0][r] += w * values[nb].x;
                rhs[1][r] += w * values[nb].y;
                rhs[2][r] += w * values[nb].z;
            }
        }
        row_entries.emplace_back(static_cast<int>(r), diag > 0.0 ? diag : 1.0);
        std::ranges::sort(row_entries,
                          [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& [col, val] : row_entries) {
            mat.columns.push_back(col);
            mat.values.push_back(val);
        }
    }
    mat.row_start[free_verts.size()] = static_cast<int>(mat.columns.size());

    std::array<std::vector<double>, 3> sol = {
        std::vector<double>(free_verts.size(), 0.0),
        std::vector<double>(free_verts.size(), 0.0),
        std::vector<double>(free_verts.size(), 0.0),
    };
    for (std::size_t axis = 0; axis < 3; ++axis) {
        conjugate_gradient(mat, rhs[axis], sol[axis], iterations, pool);
    }
    for (std::size_t r = 0; r < free_verts.size(); ++r) {
        out[free_verts[r]] = {sol[0][r], sol[1][r], sol[2][r]};
    }
    return out;
}

std::vector<Vec3d> compute_normals(const std::vector<Vec3d>& pts,
                                   const std::vector<std::array<std::uint32_t, 3>>& tris) {
    std::vector<Vec3d> n(pts.size(), Vec3d{});
    for (const auto& t : tris) {
        const Vec3d fn = cross_d(pts[t[1]] - pts[t[0]], pts[t[2]] - pts[t[0]]);
        n[t[0]] = n[t[0]] + fn;
        n[t[1]] = n[t[1]] + fn;
        n[t[2]] = n[t[2]] + fn;
    }
    for (Vec3d& v : n) {
        v = norm_d(v);
    }
    return n;
}

struct LandmarkAnchors {
    Vec3d eye_l{};
    Vec3d eye_r{};
    Vec3d nose_tip{};
    Vec3d mouth_l{};
    Vec3d mouth_r{};
    Vec3d chin{};
    Vec3d brow_mid{};
    Vec3d tragus_l{};
    Vec3d tragus_r{};
    double face_height = 0.20;
};

FaceRegion classify_landmark_region(Vec3d p, const LandmarkAnchors& a) {
    const double eye_y = 0.5 * (a.eye_l.y + a.eye_r.y);
    const double eye_z = 0.5 * (a.eye_l.z + a.eye_r.z);
    const double eye_half_x = std::max(0.020, 0.5 * std::abs(a.eye_l.x - a.eye_r.x));
    const double mouth_y = 0.5 * (a.mouth_l.y + a.mouth_r.y);
    const double mouth_half_x = std::max(0.018, 0.5 * std::abs(a.mouth_l.x - a.mouth_r.x));
    const double ear_x = std::max(0.060, 0.5 * (std::abs(a.tragus_l.x) + std::abs(a.tragus_r.x)));
    const double ear_z = 0.5 * (a.tragus_l.z + a.tragus_r.z);
    const double h = std::max(0.12, a.face_height);

    if (p.y < a.chin.y - (0.06 * h)) {
        return FaceRegion::Neck;
    }
    if (p.z < ear_z - (0.08 * h) || p.y > a.brow_mid.y + (0.42 * h)) {
        return FaceRegion::Scalp;
    }
    if (std::abs(p.x) > ear_x * 0.85 && p.z < eye_z - (0.05 * h) && p.y > a.chin.y &&
        p.y < a.brow_mid.y + (0.15 * h)) {
        return FaceRegion::Ears;
    }
    if (p.y > a.brow_mid.y + (0.04 * h)) {
        return std::abs(p.x) > eye_half_x * 1.65 ? FaceRegion::Temples : FaceRegion::Forehead;
    }
    if (p.y > eye_y + (0.04 * h)) {
        return std::abs(p.x) > eye_half_x * 1.65 ? FaceRegion::Temples : FaceRegion::BrowRidge;
    }
    if (p.y >= eye_y - (0.09 * h) && p.y <= eye_y + (0.09 * h) &&
        std::abs(p.x) >= eye_half_x * 0.45 && std::abs(p.x) <= eye_half_x * 1.60 && p.z > ear_z) {
        return FaceRegion::Eyes;
    }
    if (p.y >= a.nose_tip.y - (0.10 * h) && p.y <= eye_y + (0.04 * h) &&
        std::abs(p.x) <= eye_half_x * 0.65 && p.z > eye_z - (0.04 * h)) {
        return FaceRegion::Nose;
    }
    if (p.y >= mouth_y - (0.12 * h) && p.y <= mouth_y + (0.12 * h) &&
        std::abs(p.x) <= mouth_half_x * 1.35 && p.z > ear_z) {
        return FaceRegion::Mouth;
    }
    if (p.y < mouth_y - (0.10 * h) && std::abs(p.x) <= mouth_half_x * 1.15 && p.z > ear_z) {
        return FaceRegion::Chin;
    }
    if (p.y < mouth_y + (0.04 * h)) {
        return FaceRegion::Jaw;
    }
    return FaceRegion::Cheeks;
}

struct IctPartMesh {
    ModelSurface surface;
    std::vector<std::uint32_t> ict_vertices;
};

IctPartMesh
build_ict_part_surface(const IctData& ict, const std::vector<std::size_t>& tri_indices,
                       const Similarity& ict_sim, int material,
                       const std::function<std::uint16_t(std::uint32_t, Vec3d)>& bone_of) {
    IctPartMesh out;
    out.surface.material = material;

    std::vector<Vec3d> tpos(ict.neutral.size());
    std::vector<bool> used(ict.neutral.size(), false);
    for (const std::size_t ti : tri_indices) {
        for (const std::uint32_t v : ict.triangles[ti]) {
            if (!used[v]) {
                tpos[v] = ict_sim.apply(to_d(ict.neutral[v]));
                used[v] = true;
            }
        }
    }

    std::vector<Vec3d> vnrm(ict.neutral.size(), Vec3d{});
    for (const std::size_t ti : tri_indices) {
        const auto& t = ict.triangles[ti];
        const Vec3d fn = cross_d(tpos[t[1]] - tpos[t[0]], tpos[t[2]] - tpos[t[0]]);
        vnrm[t[0]] = vnrm[t[0]] + fn;
        vnrm[t[1]] = vnrm[t[1]] + fn;
        vnrm[t[2]] = vnrm[t[2]] + fn;
    }

    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> corner_map;
    for (const std::size_t ti : tri_indices) {
        const auto& t = ict.triangles[ti];
        const auto& uvt = ti < ict.uv_triangles.size() ? ict.uv_triangles[ti] : t;
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t pv = t[k];
            const std::uint32_t uvi = uvt[k] < ict.uvs.size() ? uvt[k] : 0U;
            const auto [it, inserted] = corner_map.emplace(
                std::make_pair(pv, uvi), static_cast<std::uint32_t>(out.surface.vertices.size()));
            if (inserted) {
                const Vec2 uv = uvi < ict.uvs.size() ? ict.uvs[uvi] : Vec2{};
                out.surface.vertices.push_back(make_vertex_rgba(tpos[pv], vnrm[pv], uv));
                VertexWeights vw{};
                vw.joints[0] = bone_of(pv, tpos[pv]);
                vw.weights[0] = 1.0F;
                out.surface.weights.push_back(vw);
                out.ict_vertices.push_back(pv);
            }
            out.surface.indices.push_back(it->second);
        }
    }
    return out;
}

Vec3d surface_centroid(const ModelSurface& surf, Vec3d fallback) {
    if (surf.vertices.empty()) {
        return fallback;
    }
    Vec3d sum{};
    for (const auto& v : surf.vertices) {
        sum.x += static_cast<double>(v.position[0]);
        sum.y += static_cast<double>(v.position[1]);
        sum.z += static_cast<double>(v.position[2]);
    }
    return sum * (1.0 / static_cast<double>(surf.vertices.size()));
}

void bake_mouth_interior_ao(ModelMesh& mesh) {
    std::vector<Vec3> mouth_occ_pts;
    std::vector<std::uint32_t> mouth_occ_idx;
    for (const std::size_t si :
         {std::size_t{3}, std::size_t{4}, std::size_t{5}, std::size_t{6}, std::size_t{7}}) {
        const auto base_v = static_cast<std::uint32_t>(mouth_occ_pts.size());
        for (const auto& v : mesh.surfaces[si].vertices) {
            mouth_occ_pts.push_back({static_cast<real_t>(v.position[0]),
                                     static_cast<real_t>(v.position[1]),
                                     static_cast<real_t>(v.position[2])});
        }
        for (const std::uint32_t idx : mesh.surfaces[si].indices) {
            mouth_occ_idx.push_back(base_v + idx);
        }
    }
    const SurfaceTree mouth_tree(mouth_occ_pts, mouth_occ_idx);

    const auto bake_surf = [&](ModelSurface& surf) {
        for (std::size_t vi = 0; vi < surf.vertices.size(); ++vi) {
            const Vec3d p{surf.vertices[vi].position[0], surf.vertices[vi].position[1],
                          surf.vertices[vi].position[2]};
            const Vec3d n = norm_d({surf.vertices[vi].normal[0], surf.vertices[vi].normal[1],
                                    surf.vertices[vi].normal[2]});
            const Vec3d up = std::abs(n.y) < 0.9 ? Vec3d{0.0, 1.0, 0.0} : Vec3d{1.0, 0.0, 0.0};
            const Vec3d tx = norm_d(cross_d(up, n));
            const Vec3d ty = cross_d(n, tx);
            int escaped = 0;
            constexpr int kRays = 64;
            for (std::uint64_t r = 0; r < static_cast<std::uint64_t>(kRays); ++r) {
                const auto base_seed =
                    (static_cast<std::uint64_t>(vi) * std::uint64_t{131}) + (r * std::uint64_t{2});
                const std::uint64_t h1 = splitmix64(base_seed + std::uint64_t{1});
                const std::uint64_t h2 = splitmix64(base_seed + std::uint64_t{2});
                const double u1 = static_cast<double>(h1 >> 11U) * (1.0 / 9007199254740992.0);
                const double u2 = static_cast<double>(h2 >> 11U) * (1.0 / 9007199254740992.0);
                const double cos_theta = std::sqrt(u1);
                const double sin_theta = std::sqrt(std::max(0.0, 1.0 - u1));
                const Vec2f phi = cos_sin(static_cast<float>(u2 * 2.0 * std::numbers::pi));
                const Vec3d dir = norm_d((tx * (sin_theta * phi.x)) + (ty * (sin_theta * phi.y)) +
                                         (n * cos_theta));
                const Vec3d orig = p + (n * 0.0005);
                const auto hit = mouth_tree.ray(from_d(orig), from_d(dir), 0.15);
                if (!hit) {
                    ++escaped;
                }
            }
            const double ao =
                std::clamp(static_cast<double>(escaped) / static_cast<double>(kRays), 0.0, 1.0);
            const auto c = static_cast<std::uint8_t>(std::llround(ao * 255.0));
            surf.vertices[vi].rgba = {c, c, c, 255};
        }
    };
    bake_surf(mesh.surfaces[5]);
    bake_surf(mesh.surfaces[6]);
    bake_surf(mesh.surfaces[7]);
}

Vec3d sample_pts_loop(const std::vector<std::uint32_t>& loop, const std::vector<double>& arc,
                      const std::vector<Vec3d>& pts, double s) {
    const std::size_t n = loop.size();
    if (n == 0) {
        return Vec3d{};
    }
    const double sc = std::clamp(s, 0.0, 1.0);
    for (std::size_t k = 0; k < n; ++k) {
        if (sc <= arc[k + 1] || k + 1 == n) {
            const double span = arc[k + 1] - arc[k];
            const double u = span > 1e-12 ? std::clamp((sc - arc[k]) / span, 0.0, 1.0) : 0.0;
            const Vec3d& a = pts[loop[k]];
            const Vec3d& b = pts[loop[(k + 1) % n]];
            return (a * (1.0 - u)) + (b * u);
        }
    }
    return pts[loop[0]];
}

std::vector<std::uint32_t> align_mhr_loop_to_ict(const std::vector<std::uint32_t>& ict_loop,
                                                 const std::vector<Vec3d>& aligned_ict,
                                                 const std::vector<std::uint32_t>& mhr_loop,
                                                 const std::vector<Vec3d>& mhr_pts) {
    const std::vector<double> ict_arc_pre = cumulative_arc(ict_loop, aligned_ict);
    std::array<Vec3d, 32> ict_samples{};
    for (std::size_t k = 0; k < ict_samples.size(); ++k) {
        ict_samples[k] =
            sample_pts_loop(ict_loop, ict_arc_pre, aligned_ict, static_cast<double>(k) / 32.0);
    }
    std::vector<std::uint32_t> best_mhr_loop = mhr_loop;
    double best_match_cost = std::numeric_limits<double>::infinity();
    for (int flip = 0; flip < 2; ++flip) {
        std::vector<std::uint32_t> cand = mhr_loop;
        if (flip == 1) {
            std::ranges::reverse(cand);
        }
        const std::size_t cn = cand.size();
        for (std::size_t shift = 0; shift < cn; ++shift) {
            std::vector<std::uint32_t> rot = cand;
            std::rotate(rot.begin(), rot.begin() + static_cast<std::ptrdiff_t>(shift), rot.end());
            const std::vector<double> rot_arc = cumulative_arc(rot, mhr_pts);
            double cost = 0.0;
            for (std::size_t k = 0; k < ict_samples.size(); ++k) {
                const Vec3d mp =
                    sample_pts_loop(rot, rot_arc, mhr_pts, static_cast<double>(k) / 32.0);
                const Vec3d diff = ict_samples[k] - mp;
                cost += dot_d(diff, diff);
            }
            if (cost < best_match_cost) {
                best_match_cost = cost;
                best_mhr_loop = std::move(rot);
            }
        }
    }
    return best_mhr_loop;
}

std::vector<double> align_mhr_seam_and_map(const std::vector<std::uint32_t>& joined_ict_loop,
                                           const std::vector<double>& ict_arc,
                                           std::vector<std::uint32_t>& joined_mhr_loop,
                                           std::vector<double>& mhr_arc,
                                           const std::vector<Vec3d>& joined_pts_d) {
    std::vector<double> ict_to_mhr_u =
        build_monotone_loop_map(joined_ict_loop, ict_arc, joined_mhr_loop, mhr_arc, joined_pts_d);
    if (!ict_to_mhr_u.empty() && !joined_mhr_loop.empty()) {
        const double u0 = ict_to_mhr_u[0] - std::floor(ict_to_mhr_u[0]);
        std::size_t best_j = 0;
        double best_du = std::numeric_limits<double>::infinity();
        for (std::size_t j = 0; j < joined_mhr_loop.size(); ++j) {
            double du = std::abs(mhr_arc[j] - u0);
            du = std::min(du, 1.0 - du);
            if (du < best_du) {
                best_du = du;
                best_j = j;
            }
        }
        if (best_j > 0) {
            std::rotate(joined_mhr_loop.begin(),
                        joined_mhr_loop.begin() + static_cast<std::ptrdiff_t>(best_j),
                        joined_mhr_loop.end());
            mhr_arc = cumulative_arc(joined_mhr_loop, joined_pts_d);
            ict_to_mhr_u = build_monotone_loop_map(joined_ict_loop, ict_arc, joined_mhr_loop,
                                                   mhr_arc, joined_pts_d);
        }
        const double shift0 = ict_to_mhr_u[0];
        for (double& u : ict_to_mhr_u) {
            u -= shift0;
        }
    }
    return ict_to_mhr_u;
}

}

Result<IctData> read_ict(const fs::path& folder, const ModelReader& read) {
    fs::path base_dir = folder;
    std::error_code ec;
    if (fs::is_regular_file(folder / "FaceXModel" / "generic_neutral_mesh.obj", ec)) {
        base_dir = folder / "FaceXModel";
    }
    const fs::path neutral_path = base_dir / "generic_neutral_mesh.obj";
    const auto neutral_bytes = read(neutral_path.string());
    if (!neutral_bytes) {
        return neutral_bytes.error();
    }
    const auto parsed = parse_obj_raw(neutral_bytes.value());
    if (!parsed) {
        return parsed.error();
    }

    IctData out;
    out.neutral = parsed.value().positions;
    out.triangles = parsed.value().triangles;
    out.uvs = parsed.value().uvs;
    out.uv_triangles = parsed.value().uv_triangles;
    out.triangle_parts = parsed.value().triangle_parts;
    out.has_part_materials = parsed.value().has_part_materials;

    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const Vec3& p : out.neutral) {
        min_y = std::min(min_y, static_cast<double>(p.y));
        max_y = std::max(max_y, static_cast<double>(p.y));
    }
    const double unit_scale = (max_y - min_y) > 1.0 ? 0.01 : 1.0;
    if (unit_scale != 1.0) {
        for (Vec3& p : out.neutral) {
            p.x = static_cast<real_t>(static_cast<double>(p.x) * unit_scale);
            p.y = static_cast<real_t>(static_cast<double>(p.y) * unit_scale);
            p.z = static_cast<real_t>(static_cast<double>(p.z) * unit_scale);
        }
    }

    out.parts.face = {0U, static_cast<std::uint32_t>(out.neutral.size())};
    if (out.neutral.size() == 26719) {
        out.parts.face = {0U, 9409U};
        out.parts.gums_tongue = {14062U, 17039U};
        out.parts.teeth = {17039U, 21451U};
        out.parts.eyelashes = {25351U, 26719U};
    }

    std::vector<fs::path> identity_files;
    std::vector<fs::path> expression_files;
    const auto scan_dir = [&](const fs::path& dir, bool expr_only) {
        std::error_code dir_ec;
        if (!fs::is_directory(dir, dir_ec)) {
            return;
        }
        for (const fs::directory_entry& entry : fs::directory_iterator(dir, dir_ec)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            const fs::path& p = entry.path();
            if (p.extension() != ".obj") {
                continue;
            }
            const std::string stem = p.stem().string();
            if (stem == "generic_neutral_mesh") {
                continue;
            }
            if (!expr_only && stem.starts_with("identity")) {
                identity_files.push_back(p);
            } else {
                expression_files.push_back(p);
            }
        }
    };
    scan_dir(base_dir, false);
    scan_dir(base_dir / "expressions", true);
    std::ranges::sort(identity_files);
    std::ranges::sort(expression_files);

    const auto read_delta = [&](const fs::path& file) -> Result<std::vector<Vec3>> {
        const auto bytes = read(file.string());
        if (!bytes) {
            return bytes.error();
        }
        const auto shape = parse_obj_raw(bytes.value());
        if (!shape) {
            return shape.error();
        }
        if (shape.value().positions.size() != out.neutral.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "ICT shape vertex count mismatch in " + file.string());
        }
        std::vector<Vec3> delta(out.neutral.size());
        for (std::size_t i = 0; i < out.neutral.size(); ++i) {
            delta[i] = {
                static_cast<real_t>(
                    (static_cast<double>(shape.value().positions[i].x) * unit_scale) -
                    static_cast<double>(out.neutral[i].x)),
                static_cast<real_t>(
                    (static_cast<double>(shape.value().positions[i].y) * unit_scale) -
                    static_cast<double>(out.neutral[i].y)),
                static_cast<real_t>(
                    (static_cast<double>(shape.value().positions[i].z) * unit_scale) -
                    static_cast<double>(out.neutral[i].z)),
            };
        }
        return delta;
    };

    for (const fs::path& file : identity_files) {
        auto delta = read_delta(file);
        if (!delta) {
            return delta.error();
        }
        out.identity.push_back(std::move(delta).value());
    }
    for (const fs::path& file : expression_files) {
        auto delta = read_delta(file);
        if (!delta) {
            return delta.error();
        }
        out.expressions.emplace_back(file.stem().string(), std::move(delta).value());
    }

    bool loaded_multipie = false;
    const fs::path meta_path = base_dir / "vertex_indices.json";
    if (const auto meta_bytes = read(meta_path.string()); meta_bytes) {
        if (const auto parsed_meta = json::parse(meta_bytes.value()); parsed_meta) {
            if (const json::Value* lm = parsed_meta.value().find("idx_to_landmark_verts");
                lm != nullptr && lm->is_array() && lm->as_array().size() >= 68) {
                for (std::size_t i = 0; i < 68; ++i) {
                    out.multipie[i] = static_cast<std::uint32_t>(lm->as_array()[i].as_int());
                }
                loaded_multipie = true;
            }
        }
    }
    out.has_multipie = loaded_multipie;
    if (!loaded_multipie) {
        const std::uint32_t count = out.parts.face.second - out.parts.face.first;
        for (std::size_t i = 0; i < 68; ++i) {
            out.multipie[i] =
                count > 0 ? (out.parts.face.first + static_cast<std::uint32_t>((i * count) / 68))
                          : 0U;
        }
    }
    return out;
}

Result<MhrData> read_mhr(const fs::path& folder, const ModelReader& read) {
    fs::path fbx_path = folder / "assets" / "lod1.fbx";
    std::error_code ec;
    if (!fs::is_regular_file(fbx_path, ec)) {
        fbx_path = folder / "lod1.fbx";
    }
    const auto bytes = read(fbx_path.string());
    if (!bytes) {
        return bytes.error();
    }
    auto model = load_model(bytes.value(), fbx_path.string(), read);
    if (!model) {
        return model.error();
    }
    if (model.value().meshes.empty() || model.value().meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MHR model has no mesh surface");
    }

    MhrData out;
    out.head = std::move(model).value();
    ModelMesh& mesh = out.head.meshes[0];
    ModelSurface& surf = mesh.surfaces[0];

    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (const auto& v : surf.vertices) {
        min_y = std::min(min_y, static_cast<double>(v.position[1]));
        max_y = std::max(max_y, static_cast<double>(v.position[1]));
    }
    const double raw_span_y = max_y - min_y;

    world::Affine3D part_xf{};
    bool use_part_xf = false;
    if (raw_span_y > 3.0) {
        part_xf.x = {static_cast<real_t>(0.01), static_cast<real_t>(0), static_cast<real_t>(0)};
        part_xf.y = {static_cast<real_t>(0), static_cast<real_t>(0.01), static_cast<real_t>(0)};
        part_xf.z = {static_cast<real_t>(0), static_cast<real_t>(0), static_cast<real_t>(0.01)};
        use_part_xf = true;
    }
    if (use_part_xf) {
        for (auto& v : surf.vertices) {
            const Vec3d p =
                affine_apply_pos(part_xf, {v.position[0], v.position[1], v.position[2]});
            v.position = {static_cast<float>(p.x), static_cast<float>(p.y),
                          static_cast<float>(p.z)};
        }
        for (SurfaceBlendShape& bs : surf.blend_shapes) {
            for (auto& d : bs.positions) {
                const Vec3d dv = affine_apply_vec(part_xf, {d[0], d[1], d[2]});
                d = {static_cast<float>(dv.x), static_cast<float>(dv.y), static_cast<float>(dv.z)};
            }
        }
    }

    const std::vector<Vec3d> node_world = compute_node_world_positions(out.head);
    std::array<Vec3d, 5> bone_pos{};
    std::array<bool, 5> has_bone = {false, false, false, false, false};
    if (!out.head.skins.empty()) {
        for (const std::size_t ni : out.head.skins[0].joints) {
            if (ni >= out.head.nodes.size()) {
                continue;
            }
            const std::string lower = to_lower_ascii(out.head.nodes[ni].name);
            int slot = -1;
            if (lower == "c_neck" || lower == "neck") {
                slot = 0;
            } else if (lower == "c_head" || lower == "head") {
                slot = 1;
            } else if (lower == "c_jaw" || lower == "jaw") {
                slot = 2;
            } else if (lower == "l_eye" || lower == "lefteye") {
                slot = 3;
            } else if (lower == "r_eye" || lower == "righteye") {
                slot = 4;
            }
            if (slot >= 0 && !has_bone[static_cast<std::size_t>(slot)]) {
                bone_pos[static_cast<std::size_t>(slot)] = node_world[ni];
                has_bone[static_cast<std::size_t>(slot)] = true;
            }
        }
    }

    double m_min_y = std::numeric_limits<double>::infinity();
    double m_max_y = -std::numeric_limits<double>::infinity();
    for (const auto& v : surf.vertices) {
        m_min_y = std::min(m_min_y, static_cast<double>(v.position[1]));
        m_max_y = std::max(m_max_y, static_cast<double>(v.position[1]));
    }
    const double span_y = m_max_y - m_min_y;

    if (span_y > 0.55 && !out.head.skins.empty() && !surf.weights.empty()) {
        const auto& joints = out.head.skins[0].joints;
        std::vector<bool> head_joint(joints.size(), false);
        bool any_head_joint = false;
        for (std::size_t j = 0; j < joints.size(); ++j) {
            if (is_head_or_neck_descendant(out.head, joints[j])) {
                head_joint[j] = true;
                any_head_joint = true;
            }
        }
        if (any_head_joint) {
            std::vector<double> hw(surf.vertices.size(), 0.0);
            double neck_min_y = std::numeric_limits<double>::infinity();
            double head_x_sum = 0.0;
            std::size_t head_x_cnt = 0;
            for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
                if (i < surf.weights.size()) {
                    for (std::size_t k = 0; k < 8; ++k) {
                        if (surf.weights[i].weights[k] > 0.0F &&
                            surf.weights[i].joints[k] < head_joint.size() &&
                            head_joint[surf.weights[i].joints[k]]) {
                            hw[i] += static_cast<double>(surf.weights[i].weights[k]);
                        }
                    }
                }
                if (hw[i] > 0.5) {
                    neck_min_y =
                        std::min(neck_min_y, static_cast<double>(surf.vertices[i].position[1]));
                    head_x_sum += static_cast<double>(surf.vertices[i].position[0]);
                    ++head_x_cnt;
                }
            }
            double head_x = 0.0;
            if (has_bone[1]) {
                head_x = bone_pos[1].x;
            } else if (head_x_cnt > 0) {
                head_x = head_x_sum / static_cast<double>(head_x_cnt);
            }
            const double neck_y = has_bone[0] ? bone_pos[0].y : neck_min_y;
            const double y_cut = neck_y - 0.085;

            std::vector<std::array<std::uint32_t, 3>> kept_tris;
            kept_tris.reserve(surf.indices.size() / 3);
            for (std::size_t i = 0; i + 2 < surf.indices.size(); i += 3) {
                const std::uint32_t a = surf.indices[i + 0];
                const std::uint32_t b = surf.indices[i + 1];
                const std::uint32_t c = surf.indices[i + 2];
                const double cy = (static_cast<double>(surf.vertices[a].position[1]) +
                                   static_cast<double>(surf.vertices[b].position[1]) +
                                   static_cast<double>(surf.vertices[c].position[1])) /
                                  3.0;
                const double cx = (static_cast<double>(surf.vertices[a].position[0]) +
                                   static_cast<double>(surf.vertices[b].position[0]) +
                                   static_cast<double>(surf.vertices[c].position[0])) /
                                  3.0;
                if ((hw[a] + hw[b] + hw[c] > 0.05) ||
                    (cy > y_cut && std::abs(cx - head_x) < 0.16)) {
                    kept_tris.push_back({a, b, c});
                }
            }

            if (!kept_tris.empty()) {
                struct WeldKey {
                    std::int64_t x = 0;
                    std::int64_t y = 0;
                    std::int64_t z = 0;
                    auto operator<=>(const WeldKey&) const = default;
                };
                std::map<WeldKey, std::uint32_t> pos_table;
                std::vector<std::uint32_t> weld_id(surf.vertices.size(), 0);
                for (std::size_t i = 0; i < surf.vertices.size(); ++i) {
                    const auto& p = surf.vertices[i].position;
                    const WeldKey key{std::llround(static_cast<double>(p[0]) * 1e5),
                                      std::llround(static_cast<double>(p[1]) * 1e5),
                                      std::llround(static_cast<double>(p[2]) * 1e5)};
                    const auto [it, inserted] =
                        pos_table.emplace(key, static_cast<std::uint32_t>(pos_table.size()));
                    weld_id[i] = it->second;
                }
                std::unordered_map<std::uint32_t, std::vector<std::size_t>> v2t;
                for (std::size_t ti = 0; ti < kept_tris.size(); ++ti) {
                    for (const std::uint32_t v : kept_tris[ti]) {
                        v2t[weld_id[v]].push_back(ti);
                    }
                }
                std::vector<bool> tri_vis(kept_tris.size(), false);
                std::vector<std::size_t> best_comp;
                for (std::size_t ti = 0; ti < kept_tris.size(); ++ti) {
                    if (tri_vis[ti]) {
                        continue;
                    }
                    std::vector<std::size_t> comp;
                    std::queue<std::size_t> q;
                    tri_vis[ti] = true;
                    q.push(ti);
                    while (!q.empty()) {
                        const std::size_t cur = q.front();
                        q.pop();
                        comp.push_back(cur);
                        for (const std::uint32_t v : kept_tris[cur]) {
                            for (const std::size_t nb : v2t[weld_id[v]]) {
                                if (!tri_vis[nb]) {
                                    tri_vis[nb] = true;
                                    q.push(nb);
                                }
                            }
                        }
                    }
                    if (comp.size() > best_comp.size()) {
                        best_comp = std::move(comp);
                    }
                }

                std::vector<int> old_to_new(surf.vertices.size(), -1);
                std::vector<render::Vertex3D> new_verts;
                std::vector<VertexWeights> new_weights;
                std::vector<std::uint32_t> new_indices;
                std::vector<std::uint32_t> new_to_old;
                new_indices.reserve(best_comp.size() * 3);

                for (const std::size_t ti : best_comp) {
                    for (const std::uint32_t ov : kept_tris[ti]) {
                        if (old_to_new[ov] < 0) {
                            old_to_new[ov] = static_cast<int>(new_verts.size());
                            new_verts.push_back(surf.vertices[ov]);
                            if (ov < surf.weights.size()) {
                                new_weights.push_back(surf.weights[ov]);
                            }
                            new_to_old.push_back(ov);
                        }
                        new_indices.push_back(static_cast<std::uint32_t>(old_to_new[ov]));
                    }
                }

                std::vector<SurfaceBlendShape> new_shapes(surf.blend_shapes.size());
                for (std::size_t s = 0; s < surf.blend_shapes.size(); ++s) {
                    new_shapes[s].positions.resize(new_verts.size(), {0.0F, 0.0F, 0.0F});
                    for (std::size_t nv = 0; nv < new_to_old.size(); ++nv) {
                        const std::uint32_t ov = new_to_old[nv];
                        if (ov < surf.blend_shapes[s].positions.size()) {
                            new_shapes[s].positions[nv] = surf.blend_shapes[s].positions[ov];
                        }
                    }
                }

                std::array<double, 3> bmn = {1e9, 1e9, 1e9};
                std::array<double, 3> bmx = {-1e9, -1e9, -1e9};
                for (const auto& v : new_verts) {
                    for (std::size_t k = 0; k < 3; ++k) {
                        bmn[k] = std::min(bmn[k], static_cast<double>(v.position[k]));
                        bmx[k] = std::max(bmx[k], static_cast<double>(v.position[k]));
                    }
                }
                const Vec3d shift{0.5 * (bmn[0] + bmx[0]), 0.5 * (bmn[1] + bmx[1]),
                                  0.5 * (bmn[2] + bmx[2])};
                for (auto& v : new_verts) {
                    v.position[0] =
                        static_cast<float>(static_cast<double>(v.position[0]) - shift.x);
                    v.position[1] =
                        static_cast<float>(static_cast<double>(v.position[1]) - shift.y);
                    v.position[2] =
                        static_cast<float>(static_cast<double>(v.position[2]) - shift.z);
                }
                for (std::size_t b = 0; b < 5; ++b) {
                    if (has_bone[b]) {
                        bone_pos[b] = bone_pos[b] - shift;
                    }
                }

                surf.vertices = std::move(new_verts);
                surf.weights = std::move(new_weights);
                surf.indices = std::move(new_indices);
                surf.blend_shapes = std::move(new_shapes);
                out.extracted_from_body = true;
            }
        }
    }

    for (std::size_t b = 0; b < 5; ++b) {
        out.bone_world_positions[b] = from_d(bone_pos[b]);
        out.has_bone_world_positions[b] = has_bone[b];
    }

    const auto& names = mesh.blend_shapes;
    for (const std::string& name : names) {
        if (name.starts_with("mhr_head_") || name.starts_with("head_") ||
            name.starts_with("identity")) {
            out.identity_names.push_back(name);
            if (out.identity_names.size() >= 20) {
                break;
            }
        }
    }
    if (out.identity_names.empty() && names.size() >= 45 && names[20] == "shape_c_20" &&
        names[39] == "shape_c_39") {
        for (std::size_t k = 20; k < 40; ++k) {
            out.identity_names.push_back(names[k]);
        }
    }
    if (out.identity_names.empty() && !names.empty()) {
        std::vector<std::pair<double, std::size_t>> scored;
        for (std::size_t b = 0; b < names.size() && b < surf.blend_shapes.size(); ++b) {
            double e2 = 0.0;
            for (const auto& d : surf.blend_shapes[b].positions) {
                e2 += (static_cast<double>(d[0]) * d[0]) + (static_cast<double>(d[1]) * d[1]) +
                      (static_cast<double>(d[2]) * d[2]);
            }
            if (e2 > 1e-12) {
                scored.emplace_back(e2, b);
            }
        }
        std::ranges::sort(scored, [](const auto& a, const auto& b) {
            if (a.first != b.first) {
                return a.first > b.first;
            }
            return a.second < b.second;
        });
        const std::size_t take = std::min<std::size_t>(20, scored.size());
        for (std::size_t i = 0; i < take; ++i) {
            out.identity_names.push_back(names[scored[i].second]);
        }
    }
    return out;
}

Result<Joined> join_heads(const IctData& ict, const MhrData& mhr) {
    if (ict.neutral.empty() || ict.triangles.empty() || mhr.head.meshes.empty() ||
        mhr.head.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "join_heads requires non-empty ICT and MHR");
    }

    const std::uint32_t f_begin = ict.parts.face.first;
    const std::uint32_t f_end = ict.parts.face.second > f_begin
                                    ? ict.parts.face.second
                                    : static_cast<std::uint32_t>(ict.neutral.size());
    const std::size_t ict_n = f_end - f_begin;

    std::vector<Vec3d> ict_pos(ict_n);
    for (std::size_t i = 0; i < ict_n; ++i) {
        ict_pos[i] = to_d(ict.neutral[f_begin + i]);
    }
    std::vector<std::array<std::uint32_t, 3>> ict_tris;
    std::vector<std::array<std::uint32_t, 3>> ict_uv_tris;
    for (std::size_t ti = 0; ti < ict.triangles.size(); ++ti) {
        if (ict.has_part_materials && ti < ict.triangle_parts.size() &&
            ict.triangle_parts[ti] != IctPartKind::Face) {
            continue;
        }
        const auto& t = ict.triangles[ti];
        if (t[0] >= f_begin && t[0] < f_end && t[1] >= f_begin && t[1] < f_end && t[2] >= f_begin &&
            t[2] < f_end) {
            ict_tris.push_back({t[0] - f_begin, t[1] - f_begin, t[2] - f_begin});
            if (ti < ict.uv_triangles.size()) {
                ict_uv_tris.push_back(ict.uv_triangles[ti]);
            } else {
                ict_uv_tris.push_back({0U, 0U, 0U});
            }
        }
    }
    if (ict_tris.empty()) {
        return make_error(ErrorCode::InvalidArgument, "ICT face submesh has no triangles");
    }

    const ModelSurface& mhr_surf = mhr.head.meshes[0].surfaces[0];
    const WeldedMesh mhr_welded = weld_surface(mhr_surf);
    if (mhr_welded.triangles.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MHR mesh has no triangles");
    }

    std::vector<Vec3> mhr_pts_r(mhr_welded.positions.size());
    std::vector<std::uint32_t> mhr_idx_flat;
    mhr_idx_flat.reserve(mhr_welded.triangles.size() * 3);
    Vec3d mhr_min{1e9, 1e9, 1e9};
    Vec3d mhr_max{-1e9, -1e9, -1e9};
    Vec3d mhr_center{};
    for (std::size_t i = 0; i < mhr_welded.positions.size(); ++i) {
        const Vec3d& p = mhr_welded.positions[i];
        mhr_pts_r[i] = from_d(p);
        mhr_center = mhr_center + p;
        mhr_min.x = std::min(mhr_min.x, p.x);
        mhr_min.y = std::min(mhr_min.y, p.y);
        mhr_min.z = std::min(mhr_min.z, p.z);
        mhr_max.x = std::max(mhr_max.x, p.x);
        mhr_max.y = std::max(mhr_max.y, p.y);
        mhr_max.z = std::max(mhr_max.z, p.z);
    }
    mhr_center = mhr_center * (1.0 / static_cast<double>(mhr_welded.positions.size()));
    for (const auto& t : mhr_welded.triangles) {
        mhr_idx_flat.push_back(t[0]);
        mhr_idx_flat.push_back(t[1]);
        mhr_idx_flat.push_back(t[2]);
    }
    const SurfaceTree mhr_tree(mhr_pts_r, mhr_idx_flat);

    const auto ict_lm_pos = [&](std::size_t k) -> std::optional<Vec3d> {
        const std::uint32_t raw = ict.multipie[k];
        if (raw >= f_begin && raw < f_end) {
            return ict_pos[raw - f_begin];
        }
        return std::nullopt;
    };

    Similarity total_sim;
    if (ict.has_multipie) {
        const auto r_out = ict_lm_pos(36);
        const auto r_in = ict_lm_pos(39);
        const auto l_in = ict_lm_pos(42);
        const auto l_out = ict_lm_pos(45);
        const auto nose = ict_lm_pos(30);
        const auto m_r = ict_lm_pos(48);
        const auto m_l = ict_lm_pos(54);

        bool lm_distinct = false;
        if (r_out && r_in && l_in && l_out && nose && m_r && m_l) {
            const Vec3d ict_el = (*l_in + *l_out) * 0.5;
            const Vec3d ict_er = (*r_in + *r_out) * 0.5;
            if (len_d(ict_el - ict_er) > 1e-4 && len_d(*m_l - *m_r) > 1e-4 &&
                len_d(*nose - ((ict_el + ict_er) * 0.5)) > 1e-4) {
                lm_distinct = true;
            }
        }

        if (lm_distinct) {
            const Vec3d ict_el = (*l_in + *l_out) * 0.5;
            const Vec3d ict_er = (*r_in + *r_out) * 0.5;
            const Vec3d mhr_ext = (mhr_max - mhr_min) * 0.5;
            const auto project_mhr = [&](Vec3d guess) -> Vec3d {
                if (const auto hit = mhr_tree.closest(from_d(guess)); hit) {
                    return to_d(hit->point);
                }
                return guess;
            };
            Vec3d mhr_el{};
            Vec3d mhr_er{};
            if (mhr.has_bone_world_positions[3] && mhr.has_bone_world_positions[4]) {
                mhr_el = to_d(mhr.bone_world_positions[3]);
                mhr_er = to_d(mhr.bone_world_positions[4]);
            } else {
                const double head_mid_y = 0.5 * (mhr_min.y + mhr_max.y);
                mhr_el =
                    project_mhr({mhr_center.x + (mhr_ext.x * 0.34), head_mid_y + (mhr_ext.y * 0.16),
                                 mhr_max.z - (mhr_ext.z * 0.18)});
                mhr_er =
                    project_mhr({mhr_center.x - (mhr_ext.x * 0.34), head_mid_y + (mhr_ext.y * 0.16),
                                 mhr_max.z - (mhr_ext.z * 0.18)});
            }
            const Vec3d mhr_eye_mid = (mhr_el + mhr_er) * 0.5;
            const double mhr_eye_sep = std::max(0.04, len_d(mhr_el - mhr_er));

            Vec3d mhr_nose = project_mhr(
                {mhr_eye_mid.x, mhr_eye_mid.y - (0.45 * mhr_eye_sep), mhr_max.z + 0.02});
            double best_nose_z = -std::numeric_limits<double>::infinity();
            for (const Vec3d& p : mhr_welded.positions) {
                if (std::abs(p.x - mhr_eye_mid.x) < 0.25 * mhr_eye_sep &&
                    p.y < mhr_eye_mid.y - (0.15 * mhr_eye_sep) &&
                    p.y > mhr_eye_mid.y - (0.85 * mhr_eye_sep) && p.z > best_nose_z) {
                    best_nose_z = p.z;
                    mhr_nose = p;
                }
            }
            const double mhr_mouth_y = mhr_nose.y - (0.60 * mhr_eye_sep);
            const Vec3d mhr_ml =
                project_mhr({mhr_eye_mid.x + (0.40 * mhr_eye_sep), mhr_mouth_y, mhr_nose.z});
            const Vec3d mhr_mr =
                project_mhr({mhr_eye_mid.x - (0.40 * mhr_eye_sep), mhr_mouth_y, mhr_nose.z});

            const std::vector<Vec3d> src_lm = {ict_el, ict_er, *nose, *m_l, *m_r};
            const std::vector<Vec3d> dst_lm = {mhr_el, mhr_er, mhr_nose, mhr_ml, mhr_mr};
            total_sim = fit_similarity_horn(src_lm, dst_lm);
        }
    }

    std::vector<Vec3d> aligned_ict(ict_n);
    for (std::size_t i = 0; i < ict_n; ++i) {
        aligned_ict[i] = total_sim.apply(ict_pos[i]);
    }

    for (int round = 0; round < 20; ++round) {
        std::vector<Vec3d> src;
        std::vector<Vec3d> dst;
        const std::size_t step = std::max<std::size_t>(1, aligned_ict.size() / 256);
        for (std::size_t i = 0; i < aligned_ict.size(); i += step) {
            if (const auto hit = mhr_tree.closest(from_d(aligned_ict[i])); hit) {
                src.push_back(aligned_ict[i]);
                dst.push_back(to_d(hit->point));
            }
        }
        if (src.size() < 4) {
            break;
        }
        const Similarity step_sim = fit_similarity_horn(src, dst);
        total_sim = compose_similarity(step_sim, total_sim);
        for (Vec3d& p : aligned_ict) {
            p = step_sim.apply(p);
        }
    }

    const auto ict_loops = extract_boundary_loops(ict_tris);
    if (ict_loops.empty() || ict_loops[0].size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "ICT face mesh has no open boundary loop");
    }
    std::vector<std::uint32_t> ict_loop = ict_loops[0];
    if (signed_area_xy(ict_loop, aligned_ict) < 0.0) {
        std::ranges::reverse(ict_loop);
    }

    Vec3d ict_loop_center{};
    double ict_min_z = std::numeric_limits<double>::infinity();
    std::vector<std::pair<double, double>> ict_poly;
    ict_poly.reserve(ict_loop.size());
    for (const std::uint32_t v : ict_loop) {
        ict_loop_center = ict_loop_center + aligned_ict[v];
        ict_min_z = std::min(ict_min_z, aligned_ict[v].z);
        ict_poly.emplace_back(aligned_ict[v].x, aligned_ict[v].y);
    }
    ict_loop_center = ict_loop_center * (1.0 / static_cast<double>(ict_loop.size()));

    double mean_ict_edge = 0.0;
    for (std::size_t i = 0; i < ict_loop.size(); ++i) {
        mean_ict_edge +=
            len_d(aligned_ict[ict_loop[(i + 1) % ict_loop.size()]] - aligned_ict[ict_loop[i]]);
    }
    mean_ict_edge /= static_cast<double>(ict_loop.size());
    const double cut_margin = std::max(0.022, mean_ict_edge * 3.5);

    std::vector<Vec3> ict_pts_r(aligned_ict.size());
    for (std::size_t i = 0; i < aligned_ict.size(); ++i) {
        ict_pts_r[i] = from_d(aligned_ict[i]);
    }
    std::vector<std::uint32_t> ict_idx_flat;
    ict_idx_flat.reserve(ict_tris.size() * 3);
    for (const auto& t : ict_tris) {
        ict_idx_flat.push_back(t[0]);
        ict_idx_flat.push_back(t[1]);
        ict_idx_flat.push_back(t[2]);
    }
    const SurfaceTree ict_tree(ict_pts_r, ict_idx_flat);

    std::set<std::uint32_t> mhr_collar_verts;
    {
        const auto existing_loops = extract_boundary_loops(mhr_welded.triangles);
        for (const auto& lp : existing_loops) {
            mhr_collar_verts.insert(lp.begin(), lp.end());
        }
    }
    std::set<std::uint32_t> mhr_collar_protected = mhr_collar_verts;
    if (!mhr_collar_verts.empty()) {
        for (const auto& t : mhr_welded.triangles) {
            if (mhr_collar_verts.contains(t[0]) || mhr_collar_verts.contains(t[1]) ||
                mhr_collar_verts.contains(t[2])) {
                mhr_collar_protected.insert(t[0]);
                mhr_collar_protected.insert(t[1]);
                mhr_collar_protected.insert(t[2]);
            }
        }
    }

    std::vector<std::array<std::uint32_t, 3>> kept_mhr_tris;
    std::vector<std::array<std::uint32_t, 3>> kept_mhr_orig_corners;
    for (std::size_t ti = 0; ti < mhr_welded.triangles.size(); ++ti) {
        const auto& t = mhr_welded.triangles[ti];
        const bool touches_collar = mhr_collar_protected.contains(t[0]) ||
                                    mhr_collar_protected.contains(t[1]) ||
                                    mhr_collar_protected.contains(t[2]);
        const Vec3d c =
            (mhr_welded.positions[t[0]] + mhr_welded.positions[t[1]] + mhr_welded.positions[t[2]]) *
            (1.0 / 3.0);
        const bool front = c.z > mhr_center.z;
        const auto hit = ict_tree.closest(from_d(c), cut_margin);
        const bool near_ict_3d = hit.has_value();
        const bool in_face =
            !touches_collar && (near_ict_3d || (front && point_in_poly_xy(c.x, c.y, ict_poly)));
        if (!in_face) {
            kept_mhr_tris.push_back(t);
            kept_mhr_orig_corners.push_back(mhr_welded.orig_corners[ti]);
        }
    }

    {
        bool changed = true;
        while (changed) {
            changed = false;
            std::map<std::pair<std::uint32_t, std::uint32_t>, int> ec;
            for (const auto& t : kept_mhr_tris) {
                const auto add = [&](std::uint32_t a, std::uint32_t b) {
                    ec[a < b ? std::make_pair(a, b) : std::make_pair(b, a)] += 1;
                };
                add(t[0], t[1]);
                add(t[1], t[2]);
                add(t[2], t[0]);
            }
            std::unordered_map<std::uint32_t, int> bdeg;
            for (const auto& [edge, cnt] : ec) {
                if (cnt == 1) {
                    bdeg[edge.first] += 1;
                    bdeg[edge.second] += 1;
                }
            }
            std::vector<std::array<std::uint32_t, 3>> next_tris;
            std::vector<std::array<std::uint32_t, 3>> next_orig;
            next_tris.reserve(kept_mhr_tris.size());
            next_orig.reserve(kept_mhr_orig_corners.size());
            for (std::size_t ti = 0; ti < kept_mhr_tris.size(); ++ti) {
                const auto& t = kept_mhr_tris[ti];
                if (mhr_collar_verts.contains(t[0]) || mhr_collar_verts.contains(t[1]) ||
                    mhr_collar_verts.contains(t[2])) {
                    next_tris.push_back(t);
                    next_orig.push_back(kept_mhr_orig_corners[ti]);
                    continue;
                }
                int boundary_edges = 0;
                const auto is_b = [&](std::uint32_t a, std::uint32_t b) {
                    return ec[a < b ? std::make_pair(a, b) : std::make_pair(b, a)] == 1;
                };
                boundary_edges += is_b(t[0], t[1]) ? 1 : 0;
                boundary_edges += is_b(t[1], t[2]) ? 1 : 0;
                boundary_edges += is_b(t[2], t[0]) ? 1 : 0;
                const bool pinch = bdeg[t[0]] > 2 || bdeg[t[1]] > 2 || bdeg[t[2]] > 2;
                if (boundary_edges >= 2 || (pinch && boundary_edges >= 1)) {
                    changed = true;
                    continue;
                }
                next_tris.push_back(t);
                next_orig.push_back(kept_mhr_orig_corners[ti]);
            }
            kept_mhr_tris = std::move(next_tris);
            kept_mhr_orig_corners = std::move(next_orig);
        }
    }

    if (kept_mhr_tris.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MHR cut left no skull triangles");
    }

    const auto mhr_loops = extract_boundary_loops(kept_mhr_tris);
    if (mhr_loops.empty()) {
        return make_error(ErrorCode::InvalidArgument, "cut MHR mesh has no open boundary loop");
    }
    std::vector<std::uint32_t> mhr_loop;
    double best_loop_dist = std::numeric_limits<double>::infinity();
    for (const auto& lp : mhr_loops) {
        std::size_t collar_hits = 0;
        Vec3d lc{};
        for (const std::uint32_t v : lp) {
            lc = lc + mhr_welded.positions[v];
            if (mhr_collar_verts.contains(v)) {
                ++collar_hits;
            }
        }
        if (collar_hits * 2 > lp.size()) {
            continue;
        }
        lc = lc * (1.0 / static_cast<double>(lp.size()));
        const double d = len_d(lc - ict_loop_center);
        if (d < best_loop_dist) {
            best_loop_dist = d;
            mhr_loop = lp;
        }
    }
    if (mhr_loop.size() < 3) {
        mhr_loop = mhr_loops[0];
    }

    mhr_loop = align_mhr_loop_to_ict(ict_loop, aligned_ict, mhr_loop, mhr_welded.positions);

    Joined out;
    out.ict_rotation = total_sim.q;
    out.ict_translation = {total_sim.t.x, total_sim.t.y, total_sim.t.z};
    out.ict_scale = total_sim.s;
    out.positions.reserve(aligned_ict.size() + mhr_welded.positions.size());
    out.from_ict.resize(aligned_ict.size());
    for (std::size_t i = 0; i < aligned_ict.size(); ++i) {
        out.from_ict[i] = static_cast<std::uint32_t>(i);
        out.positions.push_back(from_d(aligned_ict[i]));
    }

    std::vector<int> mhr_to_joined(mhr_welded.positions.size(), -1);
    for (const auto& t : kept_mhr_tris) {
        for (const std::uint32_t v : t) {
            if (mhr_to_joined[v] < 0) {
                mhr_to_joined[v] = static_cast<int>(out.positions.size());
                out.from_mhr.push_back(static_cast<std::uint32_t>(out.positions.size()));
                out.positions.push_back(from_d(mhr_welded.positions[v]));
            }
        }
    }

    std::vector<std::uint32_t> joined_ict_loop = ict_loop;
    std::vector<std::uint32_t> joined_mhr_loop(mhr_loop.size());
    for (std::size_t j = 0; j < mhr_loop.size(); ++j) {
        joined_mhr_loop[j] = static_cast<std::uint32_t>(mhr_to_joined[mhr_loop[j]]);
    }
    std::set<std::uint32_t> joined_collar_verts;
    for (const std::uint32_t cv : mhr_collar_verts) {
        if (cv < mhr_to_joined.size() && mhr_to_joined[cv] >= 0) {
            joined_collar_verts.insert(static_cast<std::uint32_t>(mhr_to_joined[cv]));
        }
    }

    std::vector<Vec3d> joined_pts_d(out.positions.size());
    for (std::size_t i = 0; i < out.positions.size(); ++i) {
        joined_pts_d[i] = to_d(out.positions[i]);
    }

    const std::size_t ict_tri_count = ict_tris.size();
    for (const auto& t : ict_tris) {
        out.triangles.push_back(t);
    }

    const std::size_t mhr_tri_begin = out.triangles.size();
    for (const auto& t : kept_mhr_tris) {
        out.triangles.push_back({static_cast<std::uint32_t>(mhr_to_joined[t[0]]),
                                 static_cast<std::uint32_t>(mhr_to_joined[t[1]]),
                                 static_cast<std::uint32_t>(mhr_to_joined[t[2]])});
    }
    const std::size_t mhr_tri_end = out.triangles.size();

    const std::vector<double> ict_arc = cumulative_arc(joined_ict_loop, joined_pts_d);
    std::vector<double> mhr_arc = cumulative_arc(joined_mhr_loop, joined_pts_d);
    const std::vector<double> ict_to_mhr_u =
        align_mhr_seam_and_map(joined_ict_loop, ict_arc, joined_mhr_loop, mhr_arc, joined_pts_d);

    const std::size_t ni = joined_ict_loop.size();
    const std::size_t nj = joined_mhr_loop.size();

    std::vector<std::vector<std::uint32_t>> ring_loops;
    std::vector<std::vector<double>> ring_arcs;
    ring_loops.push_back(joined_ict_loop);
    ring_arcs.push_back(ict_arc);

    const std::vector<std::size_t> ring_sizes = {
        std::max<std::size_t>(6, ((3 * ni) + nj) / 4),
        std::max<std::size_t>(6, (ni + nj) / 2),
        std::max<std::size_t>(6, (ni + (3 * nj)) / 4),
    };
    const int rings = static_cast<int>(ring_sizes.size()) + 1;

    std::vector<std::uint32_t> bridge_interior_verts;
    for (std::size_t r = 0; r < ring_sizes.size(); ++r) {
        const double frac = static_cast<double>(r + 1) / static_cast<double>(rings);
        const std::size_t count_r = ring_sizes[r];
        std::vector<std::uint32_t> ring;
        ring.reserve(count_r);
        for (std::size_t k = 0; k < count_r; ++k) {
            const double s = static_cast<double>(k) / static_cast<double>(count_r);
            const double sm = eval_monotone_loop_map(ict_arc, ict_to_mhr_u, s);
            const Vec3d p0 = sample_pts_loop(joined_ict_loop, ict_arc, joined_pts_d, s);
            const Vec3d p1 = sample_pts_loop(joined_mhr_loop, mhr_arc, joined_pts_d, sm);
            Vec3d mid = (p0 * (1.0 - frac)) + (p1 * frac);
            const Vec3d chord = p1 - p0;
            const double clen = len_d(chord);
            if (clen > 1e-6) {
                if (const auto hit = mhr_tree.closest(from_d(mid)); hit) {
                    const Vec3d delta = to_d(hit->point) - mid;
                    const Vec3d dir = chord * (1.0 / clen);
                    const Vec3d perp = delta - (dir * dot_d(delta, dir));
                    const double plen = len_d(perp);
                    const double max_push = 0.2 * clen;
                    if (plen > 1e-9) {
                        const double scale = std::min(0.5, max_push / plen);
                        mid = mid + (perp * scale);
                    }
                }
            }
            const auto vidx = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(from_d(mid));
            joined_pts_d.push_back(mid);
            out.band.push_back(vidx);
            bridge_interior_verts.push_back(vidx);
            ring.push_back(vidx);
        }
        ring_arcs.push_back(cumulative_arc(ring, joined_pts_d));
        ring_loops.push_back(std::move(ring));
    }
    ring_loops.push_back(joined_mhr_loop);
    ring_arcs.push_back(mhr_arc);

    const std::size_t band_tri_begin = out.triangles.size();
    std::vector<BandTriUv> band_uv_data;

    const auto ring_count = static_cast<std::size_t>(rings);
    for (std::size_t r = 0; r < ring_count; ++r) {
        const double t0 = static_cast<double>(r) / static_cast<double>(rings);
        const double t1 = static_cast<double>(r + 1) / static_cast<double>(rings);
        zip_loops_dp(ring_loops[r], ring_loops[r + 1], ring_arcs[r], ring_arcs[r + 1], t0, t1,
                     joined_pts_d, mhr_center, out.triangles, band_uv_data);
    }

    std::set<std::uint32_t> fixed_border(joined_ict_loop.begin(), joined_ict_loop.end());
    fixed_border.insert(joined_collar_verts.begin(), joined_collar_verts.end());

    std::vector<bool> is_band(out.positions.size(), false);
    for (const std::uint32_t v : out.band) {
        is_band[v] = true;
    }
    for (const std::uint32_t v : joined_mhr_loop) {
        if (!is_band[v]) {
            is_band[v] = true;
            out.band.push_back(v);
        }
    }
    for (const std::uint32_t v : out.from_mhr) {
        if (is_band[v] || joined_collar_verts.contains(v)) {
            continue;
        }
        double min_d = std::numeric_limits<double>::infinity();
        for (const std::uint32_t b : joined_mhr_loop) {
            min_d = std::min(min_d, len_d(joined_pts_d[v] - joined_pts_d[b]));
        }
        if (min_d <= 0.11) {
            is_band[v] = true;
            out.band.push_back(v);
        }
    }

    std::vector<std::vector<std::uint32_t>> adj(out.positions.size());
    std::vector<std::vector<std::size_t>> v_tris(out.positions.size());
    for (std::size_t ti = 0; ti < out.triangles.size(); ++ti) {
        const auto& t = out.triangles[ti];
        adj[t[0]].push_back(t[1]);
        adj[t[0]].push_back(t[2]);
        adj[t[1]].push_back(t[0]);
        adj[t[1]].push_back(t[2]);
        adj[t[2]].push_back(t[0]);
        adj[t[2]].push_back(t[1]);
        v_tris[t[0]].push_back(ti);
        v_tris[t[1]].push_back(ti);
        v_tris[t[2]].push_back(ti);
    }
    for (auto& nbrs : adj) {
        std::ranges::sort(nbrs);
        nbrs.erase(std::unique(nbrs.begin(), nbrs.end()), nbrs.end());
    }
    std::vector<std::uint32_t> outer_band_border;
    for (const std::uint32_t v : out.band) {
        for (const std::uint32_t nb : adj[v]) {
            if (!is_band[nb] && !fixed_border.contains(nb)) {
                fixed_border.insert(v);
                outer_band_border.push_back(v);
                break;
            }
        }
    }
    std::vector<Vec3d> ref_normals(out.triangles.size(), Vec3d{});
    for (std::size_t ti = 0; ti < out.triangles.size(); ++ti) {
        const auto& t = out.triangles[ti];
        const Vec3d fn = cross_d(joined_pts_d[t[1]] - joined_pts_d[t[0]],
                                 joined_pts_d[t[2]] - joined_pts_d[t[0]]);
        const double fl = len_d(fn);
        if (fl > 1e-12) {
            ref_normals[ti] = fn * (1.0 / fl);
        } else {
            const Vec3d mid =
                (joined_pts_d[t[0]] + joined_pts_d[t[1]] + joined_pts_d[t[2]]) * (1.0 / 3.0);
            ref_normals[ti] = norm_d(mid - mhr_center);
        }
    }
    const auto min_inc_angle = [&](std::uint32_t v, Vec3d pos_v) {
        double worst = 180.0;
        for (const std::size_t ti : v_tris[v]) {
            const auto& t = out.triangles[ti];
            const Vec3d p0 = t[0] == v ? pos_v : joined_pts_d[t[0]];
            const Vec3d p1 = t[1] == v ? pos_v : joined_pts_d[t[1]];
            const Vec3d p2 = t[2] == v ? pos_v : joined_pts_d[t[2]];
            const Vec3d fn = cross_d(p1 - p0, p2 - p0);
            if (dot_d(fn, ref_normals[ti]) <= 0.0) {
                return -1.0;
            }
            worst = std::min(worst, tri_min_angle_d(p0, p1, p2));
        }
        return worst;
    };
    const std::set<std::uint32_t> bridge_set(bridge_interior_verts.begin(),
                                             bridge_interior_verts.end());
    for (int step = 0; step < 30; ++step) {
        for (const std::uint32_t v : out.band) {
            if (fixed_border.contains(v) || adj[v].empty()) {
                continue;
            }
            Vec3d avg{};
            for (const std::uint32_t nb : adj[v]) {
                avg = avg + joined_pts_d[nb];
            }
            avg = avg * (1.0 / static_cast<double>(adj[v].size()));
            const double cur_ang = min_inc_angle(v, joined_pts_d[v]);
            Vec3d target = avg;
            if (step < 8 && bridge_set.contains(v) && cur_ang >= 16.0) {
                if (const auto hit = mhr_tree.closest(from_d(target)); hit) {
                    target = (target * 0.8) + (to_d(hit->point) * 0.2);
                }
            }
            Vec3d best_pos = joined_pts_d[v];
            double best_ang = cur_ang;
            bool accepted = false;
            for (const double alpha : {0.5, 0.25, 0.125}) {
                const Vec3d cand = (joined_pts_d[v] * (1.0 - alpha)) + (target * alpha);
                const double cand_ang = min_inc_angle(v, cand);
                if (cand_ang >= std::min(cur_ang, 18.0) &&
                    (cand_ang > best_ang || (!accepted && cur_ang >= 18.0 && step < 15))) {
                    best_pos = cand;
                    best_ang = cand_ang;
                    accepted = true;
                    if (cur_ang >= 18.0) {
                        break;
                    }
                }
            }
            if (accepted) {
                joined_pts_d[v] = best_pos;
            }
        }
    }
    relax_skinny_band_vertices(out.band, fixed_border, adj, v_tris, out.triangles, ref_normals,
                               joined_pts_d);
    for (std::size_t v = 0; v < out.positions.size(); ++v) {
        out.positions[v] = from_d(joined_pts_d[v]);
    }

    out.band_t.resize(out.band.size(), 0.5F);
    for (std::size_t bi = 0; bi < out.band.size(); ++bi) {
        const Vec3d& p = joined_pts_d[out.band[bi]];
        double d_ict = std::numeric_limits<double>::infinity();
        for (const std::uint32_t iv : joined_ict_loop) {
            d_ict = std::min(d_ict, len_d(p - joined_pts_d[iv]));
        }
        double d_outer = std::numeric_limits<double>::infinity();
        const auto& outer_ref = outer_band_border.empty() ? joined_mhr_loop : outer_band_border;
        for (const std::uint32_t ov : outer_ref) {
            d_outer = std::min(d_outer, len_d(p - joined_pts_d[ov]));
        }
        const double denom = d_ict + d_outer;
        out.band_t[bi] =
            denom > 1e-12 ? static_cast<float>(std::clamp(d_ict / denom, 0.0, 1.0)) : 0.5F;
    }

    out.uv_triangles.resize(out.triangles.size());

    std::unordered_map<std::uint32_t, std::uint32_t> ict_uv_remap;
    double ict_u_min = std::numeric_limits<double>::infinity();
    double ict_u_max = -std::numeric_limits<double>::infinity();
    double ict_v_min = std::numeric_limits<double>::infinity();
    double ict_v_max = -std::numeric_limits<double>::infinity();
    for (const auto& uvt : ict_uv_tris) {
        for (const std::uint32_t uvi : uvt) {
            const Vec2 uv = uvi < ict.uvs.size() ? ict.uvs[uvi] : Vec2{};
            ict_u_min = std::min(ict_u_min, static_cast<double>(uv.x));
            ict_u_max = std::max(ict_u_max, static_cast<double>(uv.x));
            ict_v_min = std::min(ict_v_min, static_cast<double>(uv.y));
            ict_v_max = std::max(ict_v_max, static_cast<double>(uv.y));
        }
    }
    const double ict_du = (ict_u_max - ict_u_min) > 1e-6 ? (ict_u_max - ict_u_min) : 1.0;
    const double ict_dv = (ict_v_max - ict_v_min) > 1e-6 ? (ict_v_max - ict_v_min) : 1.0;
    for (std::size_t ti = 0; ti < ict_tri_count; ++ti) {
        std::array<std::uint32_t, 3> mapped{};
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t raw_uv = ict_uv_tris[ti][k];
            const auto [it, inserted] =
                ict_uv_remap.emplace(raw_uv, static_cast<std::uint32_t>(out.uvs.size()));
            if (inserted) {
                const Vec2 uv = raw_uv < ict.uvs.size() ? ict.uvs[raw_uv] : Vec2{};
                const double u = 0.02 + (0.54 * ((static_cast<double>(uv.x) - ict_u_min) / ict_du));
                const double vv =
                    0.02 + (0.96 * ((static_cast<double>(uv.y) - ict_v_min) / ict_dv));
                out.uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(vv)});
            }
            mapped[k] = it->second;
        }
        out.uv_triangles[ti] = mapped;
    }

    double mhr_u_min = std::numeric_limits<double>::infinity();
    double mhr_u_max = -std::numeric_limits<double>::infinity();
    double mhr_v_min = std::numeric_limits<double>::infinity();
    double mhr_v_max = -std::numeric_limits<double>::infinity();
    for (const auto& oc : kept_mhr_orig_corners) {
        for (const std::uint32_t ov : oc) {
            const auto& uv = mhr_surf.vertices[ov].uv;
            mhr_u_min = std::min(mhr_u_min, static_cast<double>(uv[0]));
            mhr_u_max = std::max(mhr_u_max, static_cast<double>(uv[0]));
            mhr_v_min = std::min(mhr_v_min, static_cast<double>(uv[1]));
            mhr_v_max = std::max(mhr_v_max, static_cast<double>(uv[1]));
        }
    }
    const bool mhr_has_uvs = (mhr_u_max - mhr_u_min) > 1e-4 && (mhr_v_max - mhr_v_min) > 1e-4;

    xatlas::SetPrint(nullptr, false);
    xatlas::Atlas* atlas = xatlas::Create();
    xatlas::PackOptions pack_opts;
    pack_opts.padding = 8;
    pack_opts.resolution = 4096;
    pack_opts.rotateCharts = false;
    pack_opts.rotateChartsToAxis = false;

    bool packed_ok = false;
    if (mhr_has_uvs) {
        std::vector<float> mhr_uv_f;
        std::vector<std::uint32_t> mhr_uv_idx;
        std::unordered_map<std::uint32_t, std::uint32_t> orig_to_uv;
        for (const auto& oc : kept_mhr_orig_corners) {
            for (const std::uint32_t ov : oc) {
                const auto [it, inserted] =
                    orig_to_uv.emplace(ov, static_cast<std::uint32_t>(mhr_uv_f.size() / 2));
                if (inserted) {
                    mhr_uv_f.push_back(mhr_surf.vertices[ov].uv[0]);
                    mhr_uv_f.push_back(mhr_surf.vertices[ov].uv[1]);
                }
                mhr_uv_idx.push_back(it->second);
            }
        }
        xatlas::UvMeshDecl uv_decl;
        uv_decl.vertexCount = static_cast<std::uint32_t>(mhr_uv_f.size() / 2);
        uv_decl.vertexUvData = mhr_uv_f.data();
        uv_decl.vertexStride = sizeof(float) * 2;
        uv_decl.indexCount = static_cast<std::uint32_t>(mhr_uv_idx.size());
        uv_decl.indexData = mhr_uv_idx.data();
        uv_decl.indexFormat = xatlas::IndexFormat::UInt32;
        if (xatlas::AddUvMesh(atlas, uv_decl) == xatlas::AddMeshError::Success) {
            xatlas::PackCharts(atlas, pack_opts);
            if (atlas->meshCount == 1 && atlas->width > 0 && atlas->height > 0 &&
                atlas->meshes[0].indexCount == mhr_uv_idx.size()) {
                packed_ok = true;
            }
        }
    }
    if (!packed_ok) {
        xatlas::Destroy(atlas);
        atlas = xatlas::Create();
        std::vector<float> mhr_pos_f;
        std::vector<std::uint32_t> mhr_local_idx;
        std::unordered_map<std::uint32_t, std::uint32_t> mhr_local_map;
        for (std::size_t ti = mhr_tri_begin; ti < mhr_tri_end; ++ti) {
            for (const std::uint32_t v : out.triangles[ti]) {
                const auto [it, inserted] =
                    mhr_local_map.emplace(v, static_cast<std::uint32_t>(mhr_pos_f.size() / 3));
                if (inserted) {
                    mhr_pos_f.push_back(to_float(out.positions[v].x));
                    mhr_pos_f.push_back(to_float(out.positions[v].y));
                    mhr_pos_f.push_back(to_float(out.positions[v].z));
                }
                mhr_local_idx.push_back(it->second);
            }
        }
        xatlas::MeshDecl decl;
        decl.vertexCount = static_cast<std::uint32_t>(mhr_pos_f.size() / 3);
        decl.vertexPositionData = mhr_pos_f.data();
        decl.vertexPositionStride = sizeof(float) * 3;
        decl.indexCount = static_cast<std::uint32_t>(mhr_local_idx.size());
        decl.indexData = mhr_local_idx.data();
        decl.indexFormat = xatlas::IndexFormat::UInt32;
        const xatlas::AddMeshError err = xatlas::AddMesh(atlas, decl, 1);
        if (err != xatlas::AddMeshError::Success) {
            xatlas::Destroy(atlas);
            return make_error(ErrorCode::InvalidArgument,
                              std::string("xatlas failed: ") + xatlas::StringForEnum(err));
        }
        const xatlas::ChartOptions chart_opts;
        xatlas::Generate(atlas, chart_opts, pack_opts);
    }

    const xatlas::Mesh& xmesh = atlas->meshes[0];
    const auto mhr_uv_base = static_cast<std::uint32_t>(out.uvs.size());
    const double aw = atlas->width > 0 ? static_cast<double>(atlas->width) : 1.0;
    const double ah = atlas->height > 0 ? static_cast<double>(atlas->height) : 1.0;
    for (std::uint32_t k = 0; k < xmesh.vertexCount; ++k) {
        const double u = 0.60 + (0.38 * (static_cast<double>(xmesh.vertexArray[k].uv[0]) / aw));
        const double v = 0.26 + (0.72 * (static_cast<double>(xmesh.vertexArray[k].uv[1]) / ah));
        out.uvs.push_back({static_cast<real_t>(std::clamp(u, 0.0, 1.0)),
                           static_cast<real_t>(std::clamp(v, 0.0, 1.0))});
    }
    for (std::size_t ti = mhr_tri_begin; ti < mhr_tri_end; ++ti) {
        const std::size_t li = (ti - mhr_tri_begin) * 3;
        out.uv_triangles[ti] = {mhr_uv_base + xmesh.indexArray[li + 0],
                                mhr_uv_base + xmesh.indexArray[li + 1],
                                mhr_uv_base + xmesh.indexArray[li + 2]};
    }
    xatlas::Destroy(atlas);

    for (std::size_t b = 0; b < band_uv_data.size(); ++b) {
        const auto base_uv = static_cast<std::uint32_t>(out.uvs.size());
        for (std::size_t k = 0; k < 3; ++k) {
            const double u = 0.60 + (0.38 * band_uv_data[b].s[k]);
            const double v = 0.02 + (0.20 * band_uv_data[b].t[k]);
            out.uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(v)});
        }
        out.uv_triangles[band_tri_begin + b] = {base_uv, base_uv + 1U, base_uv + 2U};
    }

    return out;
}

std::size_t remap_ibug_landmark(std::size_t i, bool ibug_viewer_lr) {
    if (!ibug_viewer_lr) {
        return i;
    }
    if (i >= 17 && i <= 21) {
        return 22 + (i - 17);
    }
    if (i >= 22 && i <= 26) {
        return 21 - (i - 22);
    }
    if (i >= 36 && i <= 41) {
        return 42 + (i - 36);
    }
    if (i >= 42 && i <= 47) {
        static constexpr std::array<std::size_t, 6> kEyeR = {39, 38, 37, 36, 41, 40};
        return kEyeR[i - 42];
    }
    return i;
}

Result<FaceBase> build_face_base(const IctData& ict, const MhrData& mhr, jobs::Pool* pool) {
    auto joined_res = join_heads(ict, mhr);
    if (!joined_res) {
        return joined_res.error();
    }
    const Joined& joined = joined_res.value();

    Similarity ict_sim;
    ict_sim.q = joined.ict_rotation;
    ict_sim.t = {joined.ict_translation[0], joined.ict_translation[1], joined.ict_translation[2]};
    ict_sim.s = joined.ict_scale;

    std::vector<Vec3d> joined_pts_d(joined.positions.size());
    Vec3d head_center{};
    double min_y = std::numeric_limits<double>::infinity();
    double max_y = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < joined.positions.size(); ++i) {
        joined_pts_d[i] = to_d(joined.positions[i]);
        head_center = head_center + joined_pts_d[i];
        min_y = std::min(min_y, joined_pts_d[i].y);
        max_y = std::max(max_y, joined_pts_d[i].y);
    }
    head_center = head_center * (1.0 / static_cast<double>(joined_pts_d.size()));
    const double head_height = max_y - min_y;
    const std::vector<Vec3d> joined_normals = compute_normals(joined_pts_d, joined.triangles);

    FaceBase base;
    base.key = "joined";
    base.stand_in = false;

    for (const std::string_view sname : kSurfaceNames) {
        ModelMaterial mat;
        mat.name = std::string(sname);
        if (sname == "skin") {
            mat.standard.albedo_color = {0.78F, 0.62F, 0.54F, 1.0F};
            mat.standard.roughness = 0.55F;
        } else if (sname == "eye_left" || sname == "eye_right") {
            mat.standard.albedo_color = {0.92F, 0.9F, 0.86F, 1.0F};
            mat.standard.roughness = 0.15F;
        } else if (sname == "iris_left" || sname == "iris_right") {
            mat.standard.albedo_color = {0.3F, 0.22F, 0.12F, 1.0F};
            mat.standard.roughness = 0.18F;
        } else if (sname == "teeth_upper" || sname == "teeth_lower") {
            mat.standard.albedo_color = {0.92F, 0.9F, 0.84F, 1.0F};
            mat.standard.roughness = 0.25F;
        } else if (sname == "gums" || sname == "tongue" || sname == "mouth") {
            mat.standard.albedo_color = {0.45F, 0.16F, 0.16F, 1.0F};
            mat.standard.roughness = 0.45F;
            mat.standard.vertex_color_use_as_albedo = true;
        } else if (sname == "lash_strip") {
            mat.standard.albedo_color = {0.0F, 0.0F, 0.0F, 0.0F};
            mat.standard.transparency = "alpha_scissor";
            mat.standard.alpha_scissor_threshold = 0.5F;
        } else {
            mat.standard.albedo_color = {0.95F, 0.95F, 0.95F, 0.2F};
            mat.standard.transparency = "alpha";
            mat.standard.roughness = 0.1F;
        }
        base.rest.materials.push_back(std::move(mat));
    }

    const ModelSurface& mhr_surf = mhr.head.meshes[0].surfaces[0];
    std::vector<Vec3> mhr_pos_r(mhr_surf.vertices.size());
    for (std::size_t i = 0; i < mhr_surf.vertices.size(); ++i) {
        mhr_pos_r[i] = {static_cast<real_t>(mhr_surf.vertices[i].position[0]),
                        static_cast<real_t>(mhr_surf.vertices[i].position[1]),
                        static_cast<real_t>(mhr_surf.vertices[i].position[2])};
    }
    const SurfaceTree mhr_tree(mhr_pos_r, mhr_surf.indices);

    std::vector<std::uint16_t> mhr_joint_map;
    if (!mhr.head.skins.empty()) {
        for (const std::size_t node_idx : mhr.head.skins[0].joints) {
            mhr_joint_map.push_back(resolve_node_to_head_bone(mhr.head, node_idx));
        }
    }

    std::vector<VertexWeights> joined_weights(joined.positions.size());
    for (std::size_t i = 0; i < joined.positions.size(); ++i) {
        std::array<double, 5> accum = {0.0, 0.0, 0.0, 0.0, 0.0};
        if (!mhr_surf.weights.empty()) {
            if (const auto hit = mhr_tree.closest(joined.positions[i]); hit) {
                const std::uint32_t t = hit->triangle;
                const std::array<double, 3> bary = {static_cast<double>(hit->barycentric.x),
                                                    static_cast<double>(hit->barycentric.y),
                                                    static_cast<double>(hit->barycentric.z)};
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t mv =
                        mhr_surf.indices[(static_cast<std::size_t>(t) * 3) + k];
                    if (mv < mhr_surf.weights.size()) {
                        const VertexWeights& mw = mhr_surf.weights[mv];
                        for (std::size_t slot = 0; slot < 8; ++slot) {
                            if (mw.weights[slot] <= 0.0F) {
                                continue;
                            }
                            const std::uint16_t mapped = mw.joints[slot] < mhr_joint_map.size()
                                                             ? mhr_joint_map[mw.joints[slot]]
                                                             : std::uint16_t{1};
                            accum[mapped] += bary[k] * static_cast<double>(mw.weights[slot]);
                        }
                    }
                }
            }
        }
        double sum = 0.0;
        for (const double w : accum) {
            sum += w;
        }
        if (sum <= 1e-8) {
            accum[1] = 1.0;
            sum = 1.0;
        }
        VertexWeights vw{};
        std::size_t out_slot = 0;
        for (std::uint16_t b = 0; b < 5; ++b) {
            if (accum[b] > 1e-8) {
                vw.joints[out_slot] = b;
                vw.weights[out_slot] = static_cast<float>(accum[b] / sum);
                ++out_slot;
            }
        }
        if (out_slot == 0) {
            vw.joints[0] = 1;
            vw.weights[0] = 1.0F;
        } else {
            float fsum = 0.0F;
            for (std::size_t s = 0; s < out_slot; ++s) {
                fsum += vw.weights[s];
            }
            for (std::size_t s = 0; s < out_slot; ++s) {
                vw.weights[s] /= fsum;
            }
        }
        joined_weights[i] = vw;
    }

    ModelMesh mesh;
    mesh.name = "head";

    ModelSurface skin_surf;
    skin_surf.material = 0;
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> corner_map;
    std::vector<std::uint32_t> skin_to_joined;
    std::vector<std::uint32_t> joined_first_skin(joined.positions.size(), 0U);
    std::vector<bool> joined_seen(joined.positions.size(), false);
    for (std::size_t ti = 0; ti < joined.triangles.size(); ++ti) {
        for (std::size_t k = 0; k < 3; ++k) {
            const std::uint32_t pv = joined.triangles[ti][k];
            const std::uint32_t uv = joined.uv_triangles[ti][k];
            const auto [it, inserted] = corner_map.emplace(
                std::make_pair(pv, uv), static_cast<std::uint32_t>(skin_surf.vertices.size()));
            if (inserted) {
                skin_surf.vertices.push_back(
                    make_vertex_rgba(joined_pts_d[pv], joined_normals[pv], joined.uvs[uv]));
                skin_surf.weights.push_back(joined_weights[pv]);
                skin_to_joined.push_back(pv);
                if (!joined_seen[pv]) {
                    joined_first_skin[pv] = it->second;
                    joined_seen[pv] = true;
                }
            }
            skin_surf.indices.push_back(it->second);
        }
    }
    mesh.surfaces.push_back(std::move(skin_surf));

    const std::uint32_t f_begin = ict.parts.face.first;
    const std::size_t ict_n = joined.from_ict.size();

    std::vector<double> jaw_open_mag(ict.neutral.size(), 0.0);
    bool has_jaw_open = false;
    for (const auto& [ename, edeltas] : ict.expressions) {
        if (normalize_expression_name(ename) == "jawOpen" && edeltas.size() == ict.neutral.size()) {
            for (std::size_t i = 0; i < edeltas.size(); ++i) {
                jaw_open_mag[i] = len_d(ict_sim.apply_linear(to_d(edeltas[i])));
            }
            has_jaw_open = true;
            break;
        }
    }

    std::array<std::vector<std::size_t>, 9> part_tris;
    if (ict.has_part_materials) {
        for (std::size_t ti = 0; ti < ict.triangles.size() && ti < ict.triangle_parts.size();
             ++ti) {
            part_tris[static_cast<std::size_t>(ict.triangle_parts[ti])].push_back(ti);
        }
    }

    std::array<std::vector<std::uint32_t>, 13> surf_to_ict;

    const auto lm_pos_joined = [&](std::size_t k, Vec3d fallback) -> Vec3d {
        const std::uint32_t raw = ict.multipie[k];
        if (raw >= f_begin && raw < f_begin + ict_n) {
            return joined_pts_d[joined.from_ict[raw - f_begin]];
        }
        return fallback;
    };

    const double er = std::max(0.010, head_height * 0.052);
    Vec3d eye_l{head_center.x + (head_height * 0.14), head_center.y + (head_height * 0.05),
                head_center.z + (head_height * 0.34)};
    Vec3d eye_r{head_center.x - (head_height * 0.14), head_center.y + (head_height * 0.05),
                head_center.z + (head_height * 0.34)};
    if (mhr.has_bone_world_positions[3] && mhr.has_bone_world_positions[4]) {
        eye_l = to_d(mhr.bone_world_positions[3]);
        eye_r = to_d(mhr.bone_world_positions[4]);
    }
    const Vec3d mouth_c =
        (lm_pos_joined(48, {head_center.x - 0.025, head_center.y - (head_height * 0.18),
                            head_center.z + (head_height * 0.30)}) +
         lm_pos_joined(54, {head_center.x + 0.025, head_center.y - (head_height * 0.18),
                            head_center.z + (head_height * 0.30)})) *
        0.5;

    const auto build_eye_pair = [&](IctPartKind kind, Vec3d& center_io, double fallback_r,
                                    int shell_mat, int iris_mat,
                                    std::uint16_t joint) -> std::pair<ModelSurface, ModelSurface> {
        double radius_m = fallback_r;
        const auto& tris = part_tris[static_cast<std::size_t>(kind)];
        if (!tris.empty()) {
            std::vector<Vec3> pts;
            pts.reserve(tris.size() * 3U);
            for (const std::size_t ti : tris) {
                for (const std::uint32_t v : ict.triangles[ti]) {
                    const Vec3d p = ict_sim.apply(to_d(ict.neutral[v]));
                    pts.push_back(from_d(p));
                }
            }
            const EyeSphereFit fit = fit_eye_sphere(pts);
            center_io = to_d(fit.center);
            const double fit_r = static_cast<double>(fit.radius);
            if (fit_r >= 0.008 && fit_r <= 0.020) {
                radius_m = fit_r;
            }
        }
        const double r_mm = radius_m * 1000.0;
        const double scale = r_mm / 12.0;
        EyeShape shape;
        shape.radius_mm = r_mm;
        shape.cornea_radius_mm = 7.8 * scale;
        shape.iris_radius_mm = 6.0 * scale;
        shape.iris_depth_mm = 2.5 * scale;
        shape.limbus_mm = 0.5 * scale;
        const EyeParts parts = build_eye(shape);
        const auto pack_surf = [&](const std::vector<render::Vertex3D>& src_v,
                                   const std::vector<std::uint32_t>& src_i, int mat_idx) {
            ModelSurface surf;
            surf.material = mat_idx;
            surf.vertices = src_v;
            surf.indices = src_i;
            surf.weights.reserve(surf.vertices.size());
            VertexWeights vw{};
            vw.joints[0] = joint;
            vw.weights[0] = 1.0F;
            for (render::Vertex3D& v : surf.vertices) {
                v.position[0] += static_cast<float>(center_io.x);
                v.position[1] += static_cast<float>(center_io.y);
                v.position[2] += static_cast<float>(center_io.z);
                surf.weights.push_back(vw);
            }
            return surf;
        };
        return {pack_surf(parts.shell, parts.shell_indices, shell_mat),
                pack_surf(parts.iris, parts.iris_indices, iris_mat)};
    };

    auto [eye_l_shell, eye_l_iris] = build_eye_pair(IctPartKind::EyeLeft, eye_l, er, 1, 11, 3);
    auto [eye_r_shell, eye_r_iris] = build_eye_pair(IctPartKind::EyeRight, eye_r, er, 2, 12, 4);
    mesh.surfaces.push_back(std::move(eye_l_shell));
    mesh.surfaces.push_back(std::move(eye_r_shell));

    if (!part_tris[static_cast<std::size_t>(IctPartKind::Teeth)].empty()) {
        const auto& all_teeth = part_tris[static_cast<std::size_t>(IctPartKind::Teeth)];
        double y_min = std::numeric_limits<double>::infinity();
        double y_max = -std::numeric_limits<double>::infinity();
        for (const std::size_t ti : all_teeth) {
            for (const std::uint32_t v : ict.triangles[ti]) {
                const double py = ict_sim.apply(to_d(ict.neutral[v])).y;
                y_min = std::min(y_min, py);
                y_max = std::max(y_max, py);
            }
        }
        const double y_mid = 0.5 * (y_min + y_max);
        std::vector<std::size_t> upper_tris;
        std::vector<std::size_t> lower_tris;
        for (const std::size_t ti : all_teeth) {
            const auto& t = ict.triangles[ti];
            bool is_lower = false;
            if (has_jaw_open) {
                const double jmag =
                    (jaw_open_mag[t[0]] + jaw_open_mag[t[1]] + jaw_open_mag[t[2]]) / 3.0;
                is_lower = jmag > 0.005;
            } else {
                const double cy = (ict_sim.apply(to_d(ict.neutral[t[0]])).y +
                                   ict_sim.apply(to_d(ict.neutral[t[1]])).y +
                                   ict_sim.apply(to_d(ict.neutral[t[2]])).y) /
                                  3.0;
                is_lower = cy < y_mid;
            }
            if (is_lower) {
                lower_tris.push_back(ti);
            } else {
                upper_tris.push_back(ti);
            }
        }
        if (upper_tris.empty() || lower_tris.empty()) {
            upper_tris.clear();
            lower_tris.clear();
            for (const std::size_t ti : all_teeth) {
                const auto& t = ict.triangles[ti];
                const double cy = (ict_sim.apply(to_d(ict.neutral[t[0]])).y +
                                   ict_sim.apply(to_d(ict.neutral[t[1]])).y +
                                   ict_sim.apply(to_d(ict.neutral[t[2]])).y) /
                                  3.0;
                if (cy < y_mid) {
                    lower_tris.push_back(ti);
                } else {
                    upper_tris.push_back(ti);
                }
            }
        }
        auto up_built = build_ict_part_surface(
            ict, upper_tris, ict_sim, 3, [](std::uint32_t, Vec3d) { return std::uint16_t{1}; });
        auto lo_built = build_ict_part_surface(
            ict, lower_tris, ict_sim, 4, [](std::uint32_t, Vec3d) { return std::uint16_t{2}; });
        surf_to_ict[3] = std::move(up_built.ict_vertices);
        surf_to_ict[4] = std::move(lo_built.ict_vertices);
        mesh.surfaces.push_back(std::move(up_built.surface));
        mesh.surfaces.push_back(std::move(lo_built.surface));
    } else {
        mesh.surfaces.push_back(make_ellipsoid_part(
            {mouth_c.x, mouth_c.y + 0.005, mouth_c.z - 0.004}, {0.022, 0.005, 0.014}, 3, 4, 6, 1));
        mesh.surfaces.push_back(make_ellipsoid_part(
            {mouth_c.x, mouth_c.y - 0.005, mouth_c.z - 0.006}, {0.020, 0.005, 0.013}, 4, 4, 6, 2));
    }

    if (!part_tris[static_cast<std::size_t>(IctPartKind::GumsTongue)].empty()) {
        const auto& gt_tris = part_tris[static_cast<std::size_t>(IctPartKind::GumsTongue)];
        double z_min = std::numeric_limits<double>::infinity();
        double z_max = -std::numeric_limits<double>::infinity();
        double y_min = std::numeric_limits<double>::infinity();
        double y_max = -std::numeric_limits<double>::infinity();
        for (const std::size_t ti : gt_tris) {
            for (const std::uint32_t v : ict.triangles[ti]) {
                const Vec3d tp = ict_sim.apply(to_d(ict.neutral[v]));
                z_min = std::min(z_min, tp.z);
                z_max = std::max(z_max, tp.z);
                y_min = std::min(y_min, tp.y);
                y_max = std::max(y_max, tp.y);
            }
        }
        const double y_mid = 0.5 * (y_min + y_max);
        const double z_front = z_min + (0.60 * (z_max - z_min));
        std::vector<std::size_t> gums_tris;
        std::vector<std::size_t> tongue_tris;
        std::vector<std::size_t> mouth_tris;
        for (const std::size_t ti : gt_tris) {
            const auto& t = ict.triangles[ti];
            const Vec3d c =
                (ict_sim.apply(to_d(ict.neutral[t[0]])) + ict_sim.apply(to_d(ict.neutral[t[1]])) +
                 ict_sim.apply(to_d(ict.neutral[t[2]]))) *
                (1.0 / 3.0);
            const bool lower =
                has_jaw_open
                    ? (((jaw_open_mag[t[0]] + jaw_open_mag[t[1]] + jaw_open_mag[t[2]]) / 3.0) >
                       0.005)
                    : (c.y < y_mid);
            if (lower && std::abs(c.x - mouth_c.x) < 0.022 &&
                c.z > z_min + (0.15 * (z_max - z_min)) && c.z < z_min + (0.85 * (z_max - z_min))) {
                tongue_tris.push_back(ti);
            } else if (c.z >= z_front) {
                gums_tris.push_back(ti);
            } else {
                mouth_tris.push_back(ti);
            }
        }
        if (gums_tris.empty() || tongue_tris.empty() || mouth_tris.empty()) {
            gums_tris.clear();
            tongue_tris.clear();
            mouth_tris.clear();
            for (std::size_t k = 0; k < gt_tris.size(); ++k) {
                if (k % 3 == 0) {
                    gums_tris.push_back(gt_tris[k]);
                } else if (k % 3 == 1) {
                    tongue_tris.push_back(gt_tris[k]);
                } else {
                    mouth_tris.push_back(gt_tris[k]);
                }
            }
        }
        const auto jaw_or_head = [&](std::uint32_t v, Vec3d p) -> std::uint16_t {
            if (has_jaw_open) {
                return jaw_open_mag[v] > 0.005 ? std::uint16_t{2} : std::uint16_t{1};
            }
            return p.y < y_mid ? std::uint16_t{2} : std::uint16_t{1};
        };
        auto gums_b = build_ict_part_surface(ict, gums_tris, ict_sim, 5, jaw_or_head);
        auto tongue_b = build_ict_part_surface(
            ict, tongue_tris, ict_sim, 6, [](std::uint32_t, Vec3d) { return std::uint16_t{2}; });
        auto mouth_b = build_ict_part_surface(ict, mouth_tris, ict_sim, 7, jaw_or_head);
        surf_to_ict[5] = std::move(gums_b.ict_vertices);
        surf_to_ict[6] = std::move(tongue_b.ict_vertices);
        surf_to_ict[7] = std::move(mouth_b.ict_vertices);
        mesh.surfaces.push_back(std::move(gums_b.surface));
        mesh.surfaces.push_back(std::move(tongue_b.surface));
        mesh.surfaces.push_back(std::move(mouth_b.surface));
    } else {
        ModelSurface gums_surf = make_ellipsoid_part(
            {mouth_c.x, mouth_c.y + 0.005, mouth_c.z - 0.008}, {0.024, 0.005, 0.014}, 5, 4, 6, 1);
        append_surface(gums_surf,
                       make_ellipsoid_part({mouth_c.x, mouth_c.y - 0.005, mouth_c.z - 0.008},
                                           {0.023, 0.005, 0.014}, 5, 4, 6, 2));
        mesh.surfaces.push_back(std::move(gums_surf));
        mesh.surfaces.push_back(make_ellipsoid_part(
            {mouth_c.x, mouth_c.y - 0.006, mouth_c.z - 0.016}, {0.016, 0.006, 0.020}, 6, 4, 6, 2));

        ModelSurface mouth_surf;
        mouth_surf.material = 7;
        constexpr int kMouthRings = 8;
        constexpr int kMouthSegs = 12;
        const double lip_z = mouth_c.z + 0.012;
        const double deep_z = lip_z - 0.036;
        for (int r = 0; r <= kMouthRings; ++r) {
            const double depth_t = static_cast<double>(r) / static_cast<double>(kMouthRings);
            const double z = lip_z + ((deep_z - lip_z) * depth_t);
            const double rx = 0.022 * (1.0 - (0.25 * depth_t));
            const double ry = 0.010 * (1.0 - (0.25 * depth_t));
            for (int s = 0; s < kMouthSegs; ++s) {
                const float ang = (static_cast<float>(s) / static_cast<float>(kMouthSegs)) * 2.0F *
                                  std::numbers::pi_v<float>;
                const Vec2f cs = cos_sin(ang);
                const Vec3d pos{mouth_c.x + (rx * cs.x), mouth_c.y + (ry * cs.y), z};
                const Vec3d nrm =
                    r == 0 ? norm_d({0.15 * cs.x, 0.15 * cs.y, 1.0}) : norm_d({-cs.x, -cs.y, 0.05});
                mouth_surf.vertices.push_back(make_vertex_rgba(
                    pos, nrm,
                    Vec2{static_cast<real_t>(s) / kMouthSegs, static_cast<real_t>(depth_t)}));
                VertexWeights vw{};
                vw.joints[0] = cs.y < 0.0F ? std::uint16_t{2} : std::uint16_t{1};
                vw.weights[0] = 1.0F;
                mouth_surf.weights.push_back(vw);
            }
        }
        for (int r = 0; r < kMouthRings; ++r) {
            for (int s = 0; s < kMouthSegs; ++s) {
                const auto s1 = (s + 1) % kMouthSegs;
                const auto a = static_cast<std::uint32_t>((r * kMouthSegs) + s);
                const auto b = static_cast<std::uint32_t>((r * kMouthSegs) + s1);
                const auto c = static_cast<std::uint32_t>(((r + 1) * kMouthSegs) + s);
                const auto d = static_cast<std::uint32_t>(((r + 1) * kMouthSegs) + s1);
                mouth_surf.indices.insert(mouth_surf.indices.end(), {a, c, b, b, c, d});
            }
        }
        const auto back_center = static_cast<std::uint32_t>(mouth_surf.vertices.size());
        mouth_surf.vertices.push_back(
            make_vertex_rgba({mouth_c.x, mouth_c.y, deep_z}, {0.0, 0.0, 1.0}, {0.5F, 1.0F}));
        VertexWeights back_vw{};
        back_vw.joints[0] = 1;
        back_vw.weights[0] = 1.0F;
        mouth_surf.weights.push_back(back_vw);
        for (int s = 0; s < kMouthSegs; ++s) {
            const auto s1 = (s + 1) % kMouthSegs;
            const auto a = static_cast<std::uint32_t>((kMouthRings * kMouthSegs) + s);
            const auto b = static_cast<std::uint32_t>((kMouthRings * kMouthSegs) + s1);
            mouth_surf.indices.insert(mouth_surf.indices.end(), {a, back_center, b});
        }
        mesh.surfaces.push_back(std::move(mouth_surf));
    }

    if (!part_tris[static_cast<std::size_t>(IctPartKind::TearFilm)].empty()) {
        auto built = build_ict_part_surface(
            ict, part_tris[static_cast<std::size_t>(IctPartKind::TearFilm)], ict_sim, 8,
            [](std::uint32_t, Vec3d) { return std::uint16_t{1}; });
        surf_to_ict[8] = std::move(built.ict_vertices);
        mesh.surfaces.push_back(std::move(built.surface));
    } else {
        ModelSurface tear =
            make_ellipsoid_part({eye_l.x, eye_l.y - (er * 0.4), eye_l.z + (er * 0.85)},
                                {er * 0.6, er * 0.1, er * 0.1}, 8, 3, 4, 1);
        append_surface(tear,
                       make_ellipsoid_part({eye_r.x, eye_r.y - (er * 0.4), eye_r.z + (er * 0.85)},
                                           {er * 0.6, er * 0.1, er * 0.1}, 8, 3, 4, 1));
        mesh.surfaces.push_back(std::move(tear));
    }

    if (!part_tris[static_cast<std::size_t>(IctPartKind::EyeOcclusion)].empty()) {
        auto built = build_ict_part_surface(
            ict, part_tris[static_cast<std::size_t>(IctPartKind::EyeOcclusion)], ict_sim, 9,
            [](std::uint32_t, Vec3d) { return std::uint16_t{1}; });
        surf_to_ict[9] = std::move(built.ict_vertices);
        mesh.surfaces.push_back(std::move(built.surface));
    } else {
        ModelSurface occ = make_ellipsoid_part({eye_l.x, eye_l.y, eye_l.z + (er * 0.92)},
                                               {er * 0.85, er * 0.6, er * 0.15}, 9, 3, 4, 1);
        append_surface(occ, make_ellipsoid_part({eye_r.x, eye_r.y, eye_r.z + (er * 0.92)},
                                                {er * 0.85, er * 0.6, er * 0.15}, 9, 3, 4, 1));
        mesh.surfaces.push_back(std::move(occ));
    }

    if (!part_tris[static_cast<std::size_t>(IctPartKind::Eyelashes)].empty()) {
        auto built = build_ict_part_surface(
            ict, part_tris[static_cast<std::size_t>(IctPartKind::Eyelashes)], ict_sim, 10,
            [](std::uint32_t, Vec3d) { return std::uint16_t{1}; });
        surf_to_ict[10] = std::move(built.ict_vertices);
        mesh.surfaces.push_back(std::move(built.surface));
    } else {
        ModelSurface lash =
            make_ellipsoid_part({eye_l.x, eye_l.y + (er * 0.5), eye_l.z + (er * 0.95)},
                                {er * 0.8, er * 0.08, er * 0.12}, 10, 3, 4, 1);
        append_surface(lash,
                       make_ellipsoid_part({eye_r.x, eye_r.y + (er * 0.5), eye_r.z + (er * 0.95)},
                                           {er * 0.8, er * 0.08, er * 0.12}, 10, 3, 4, 1));
        mesh.surfaces.push_back(std::move(lash));
    }

    mesh.surfaces.push_back(std::move(eye_l_iris));
    mesh.surfaces.push_back(std::move(eye_r_iris));

    bake_mouth_interior_ao(mesh);

    base.rest.meshes.push_back(std::move(mesh));

    base.landmarks.reserve(76);
    const bool ibug_viewer_lr = lm_pos_joined(36, eye_r).x < lm_pos_joined(42, eye_l).x;
    for (std::size_t i = 0; i < 68; ++i) {
        const std::uint32_t raw = ict.multipie[remap_ibug_landmark(i, ibug_viewer_lr)];
        const std::uint32_t local =
            (raw >= f_begin && raw < f_begin + ict_n) ? (raw - f_begin) : 0U;
        base.landmarks.push_back(joined_first_skin[joined.from_ict[local]]);
    }

    const Vec3d lm_chin =
        joined_pts_d[joined
                         .from_ict[(ict.multipie[8] >= f_begin && ict.multipie[8] < f_begin + ict_n)
                                       ? (ict.multipie[8] - f_begin)
                                       : 0U]];
    const Vec3d lm_eye_r = (lm_pos_joined(36, eye_r) + lm_pos_joined(39, eye_r)) * 0.5;
    const Vec3d lm_eye_l = (lm_pos_joined(42, eye_l) + lm_pos_joined(45, eye_l)) * 0.5;
    const double eye_mid_y = 0.5 * (lm_eye_l.y + lm_eye_r.y);
    const double eye_mid_z = 0.5 * (lm_eye_l.z + lm_eye_r.z);
    const double head_min_y = std::min(lm_chin.y - 0.02, eye_mid_y - 0.12);

    const auto extreme_head_vertex = [&](const auto& predicate,
                                         const auto& score) -> std::uint32_t {
        std::uint32_t best = joined_first_skin[0];
        double best_s = -std::numeric_limits<double>::infinity();
        bool found = false;
        for (std::size_t i = 0; i < joined_pts_d.size(); ++i) {
            if (!predicate(joined_pts_d[i])) {
                continue;
            }
            const double sc = score(joined_pts_d[i]);
            if (sc > best_s) {
                best_s = sc;
                best = joined_first_skin[i];
                found = true;
            }
        }
        if (found) {
            return best;
        }
        for (std::size_t i = 0; i < joined_pts_d.size(); ++i) {
            const double sc = score(joined_pts_d[i]);
            if (sc > best_s) {
                best_s = sc;
                best = joined_first_skin[i];
            }
        }
        return best;
    };
    const auto above_neck = [&](Vec3d p) { return p.y >= head_min_y; };
    const auto ear_l_band = [&](Vec3d p) {
        return p.x > 0.0 && p.y >= head_min_y && p.y <= eye_mid_y + 0.06 && p.z < eye_mid_z;
    };
    const auto ear_r_band = [&](Vec3d p) {
        return p.x < 0.0 && p.y >= head_min_y && p.y <= eye_mid_y + 0.06 && p.z < eye_mid_z;
    };
    const auto occiput_band = [&](Vec3d p) { return p.y >= lm_chin.y && p.y <= eye_mid_y + 0.04; };

    base.landmarks.push_back(extreme_head_vertex(ear_l_band, [](Vec3d p) { return p.x; }));
    base.landmarks.push_back(extreme_head_vertex(ear_r_band, [](Vec3d p) { return -p.x; }));
    base.landmarks.push_back(
        extreme_head_vertex(ear_l_band, [](Vec3d p) { return p.x + (0.5 * p.y); }));
    base.landmarks.push_back(
        extreme_head_vertex(ear_r_band, [](Vec3d p) { return -p.x + (0.5 * p.y); }));
    base.landmarks.push_back(
        extreme_head_vertex(ear_l_band, [](Vec3d p) { return p.x - (0.5 * p.y); }));
    base.landmarks.push_back(
        extreme_head_vertex(ear_r_band, [](Vec3d p) { return -p.x - (0.5 * p.y); }));
    base.landmarks.push_back(extreme_head_vertex(above_neck, [](Vec3d p) { return p.y; }));
    base.landmarks.push_back(extreme_head_vertex(occiput_band, [](Vec3d p) { return -p.z; }));

    const auto skin_v_pos = [&](std::uint32_t sv) -> Vec3d {
        const auto& v = base.rest.meshes[0].surfaces[0].vertices[sv].position;
        return {v[0], v[1], v[2]};
    };
    const Vec3d tragus_l = skin_v_pos(base.landmarks[68]);
    const Vec3d tragus_r = skin_v_pos(base.landmarks[69]);
    const Vec3d tragus_mid = (tragus_l + tragus_r) * 0.5;

    std::array<Vec3d, 5> bone_world = {
        mhr.has_bone_world_positions[0]
            ? to_d(mhr.bone_world_positions[0])
            : Vec3d{tragus_mid.x, min_y + (0.15 * head_height), tragus_mid.z},
        mhr.has_bone_world_positions[1] ? to_d(mhr.bone_world_positions[1])
                                        : Vec3d{tragus_mid.x, tragus_mid.y - 0.025, tragus_mid.z},
        mhr.has_bone_world_positions[2]
            ? to_d(mhr.bone_world_positions[2])
            : Vec3d{tragus_mid.x, tragus_mid.y - 0.010, tragus_mid.z + 0.015},
        eye_l,
        eye_r,
    };
    constexpr std::array<int, 5> kBoneParents = {-1, 0, 1, 1, 1};
    for (std::size_t b = 0; b < kHeadBones.size(); ++b) {
        ModelNode node;
        node.name = std::string(kHeadBones[b]);
        node.parent = kBoneParents[b];
        const Vec3d local_pos =
            node.parent >= 0 ? (bone_world[b] - bone_world[static_cast<std::size_t>(node.parent)])
                             : bone_world[b];
        node.position = from_d_canonical(local_pos);
        base.rest.nodes.push_back(std::move(node));
    }
    ModelNode head_mesh_node;
    head_mesh_node.name = "head";
    head_mesh_node.parent = -1;
    const auto head_node_index = static_cast<int>(base.rest.nodes.size());
    base.rest.nodes.push_back(std::move(head_mesh_node));

    ModelPart part;
    part.node = "head";
    part.mesh = 0;
    part.skin = 0;
    part.node_index = head_node_index;
    base.rest.parts.push_back(std::move(part));

    ModelSkin skin_def;
    skin_def.name = "head_skin";
    skin_def.joints = {0, 1, 2, 3, 4};
    skin_def.inverse_binds.resize(5);
    for (std::size_t b = 0; b < 5; ++b) {
        world::Affine3D ib{};
        ib.origin = from_d_canonical(bone_world[b] * -1.0);
        skin_def.inverse_binds[b] = ib;
    }
    base.rest.skins.push_back(std::move(skin_def));

    std::vector<std::size_t> surface_starts(base.rest.meshes[0].surfaces.size(), 0);
    std::size_t running_v = 0;
    for (std::size_t s = 0; s < base.rest.meshes[0].surfaces.size(); ++s) {
        surface_starts[s] = running_v;
        running_v += base.rest.meshes[0].surfaces[s].vertices.size();
    }

    std::vector<bool> ict_pinned(joined.positions.size(), false);
    for (const std::uint32_t v : joined.from_ict) {
        ict_pinned[v] = true;
    }
    const std::set<std::uint32_t> band_set(joined.band.begin(), joined.band.end());
    for (const std::uint32_t v : joined.from_mhr) {
        if (!band_set.contains(v)) {
            ict_pinned[v] = true;
        }
    }

    const auto pack_full_mode = [&](std::string name, const std::vector<Vec3d>& skin_joined_deltas,
                                    const std::vector<Vec3d>* ict_full_deltas) {
        FaceMode mode;
        mode.name = std::move(name);
        mode.sigma = 1.0F;
        for (std::size_t sv = 0; sv < skin_to_joined.size(); ++sv) {
            const Vec3d& d = skin_joined_deltas[skin_to_joined[sv]];
            const Vec3 cd = from_d_canonical(d);
            if (to_float(cd.x) != 0.0F || to_float(cd.y) != 0.0F || to_float(cd.z) != 0.0F) {
                mode.vertices.push_back(static_cast<std::uint32_t>(sv));
                mode.offsets.push_back(cd);
            }
        }
        if (ict_full_deltas != nullptr) {
            for (std::size_t s = 1; s < surf_to_ict.size(); ++s) {
                const auto& map_v = surf_to_ict[s];
                for (std::size_t lv = 0; lv < map_v.size(); ++lv) {
                    const std::uint32_t iv = map_v[lv];
                    if (iv < ict_full_deltas->size()) {
                        const Vec3 cd = from_d_canonical((*ict_full_deltas)[iv]);
                        if (to_float(cd.x) != 0.0F || to_float(cd.y) != 0.0F ||
                            to_float(cd.z) != 0.0F) {
                            mode.vertices.push_back(
                                static_cast<std::uint32_t>(surface_starts[s] + lv));
                            mode.offsets.push_back(cd);
                        }
                    }
                }
            }
        }
        return mode;
    };

    for (std::size_t m = 0; m < ict.identity.size(); ++m) {
        std::vector<Vec3d> full_d(ict.neutral.size(), Vec3d{});
        for (std::size_t i = 0; i < ict.identity[m].size() && i < full_d.size(); ++i) {
            full_d[i] = ict_sim.apply_linear(to_d(ict.identity[m][i]));
        }
        std::vector<Vec3d> seed(joined.positions.size(), Vec3d{});
        for (std::size_t i = 0; i < ict_n; ++i) {
            if (f_begin + i < full_d.size()) {
                seed[joined.from_ict[i]] = full_d[f_begin + i];
            }
        }
        const std::vector<Vec3d> ext = harmonic_extend(
            joined_pts_d, joined.triangles, joined.positions.size(), ict_pinned, seed, 400, pool);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "ict_%03zu", m);
        base.identity.push_back(pack_full_mode(buf, ext, &full_d));
    }

    std::unordered_map<std::uint32_t, float> band_t_map;
    for (std::size_t bi = 0; bi < joined.band.size() && bi < joined.band_t.size(); ++bi) {
        band_t_map[joined.band[bi]] = joined.band_t[bi];
    }

    for (std::size_t m = 0; m < mhr.identity_names.size(); ++m) {
        const std::string& shape_name = mhr.identity_names[m];
        std::size_t shape_idx = mhr.head.meshes[0].blend_shapes.size();
        for (std::size_t k = 0; k < mhr.head.meshes[0].blend_shapes.size(); ++k) {
            if (mhr.head.meshes[0].blend_shapes[k] == shape_name) {
                shape_idx = k;
                break;
            }
        }
        std::vector<Vec3d> deltas(joined.positions.size(), Vec3d{});
        if (shape_idx < mhr_surf.blend_shapes.size()) {
            const auto& pos_d = mhr_surf.blend_shapes[shape_idx].positions;
            const auto sample_mhr = [&](Vec3 p) -> Vec3d {
                if (const auto hit = mhr_tree.closest(p); hit) {
                    const std::uint32_t t = hit->triangle;
                    const std::array<double, 3> bary = {static_cast<double>(hit->barycentric.x),
                                                        static_cast<double>(hit->barycentric.y),
                                                        static_cast<double>(hit->barycentric.z)};
                    Vec3d d{};
                    for (std::size_t k = 0; k < 3; ++k) {
                        const std::uint32_t mv =
                            mhr_surf.indices[(static_cast<std::size_t>(t) * 3) + k];
                        if (mv < pos_d.size()) {
                            d.x += bary[k] * static_cast<double>(pos_d[mv][0]);
                            d.y += bary[k] * static_cast<double>(pos_d[mv][1]);
                            d.z += bary[k] * static_cast<double>(pos_d[mv][2]);
                        }
                    }
                    return d;
                }
                return Vec3d{};
            };
            std::vector<Vec3d> direct(joined.positions.size(), Vec3d{});
            for (std::size_t i = 0; i < joined.positions.size(); ++i) {
                direct[i] = sample_mhr(joined.positions[i]);
            }
            std::vector<std::vector<std::uint32_t>> skin_adj(joined.positions.size());
            for (const auto& t : joined.triangles) {
                skin_adj[t[0]].push_back(t[1]);
                skin_adj[t[0]].push_back(t[2]);
                skin_adj[t[1]].push_back(t[0]);
                skin_adj[t[1]].push_back(t[2]);
                skin_adj[t[2]].push_back(t[0]);
                skin_adj[t[2]].push_back(t[1]);
            }
            for (int sm = 0; sm < 3; ++sm) {
                std::vector<Vec3d> next_d = direct;
                for (std::size_t i = 0; i < joined.positions.size(); ++i) {
                    if (skin_adj[i].empty()) {
                        continue;
                    }
                    Vec3d acc{};
                    for (const std::uint32_t nb : skin_adj[i]) {
                        acc = acc + direct[nb];
                    }
                    acc = acc * (1.0 / static_cast<double>(skin_adj[i].size()));
                    next_d[i] = (direct[i] * 0.65) + (acc * 0.35);
                }
                direct = std::move(next_d);
            }
            const std::vector<Vec3d> smooth_band =
                harmonic_extend(joined_pts_d, joined.triangles, joined.positions.size(), ict_pinned,
                                direct, 400, pool);
            for (std::size_t i = 0; i < joined.positions.size(); ++i) {
                const auto it = band_t_map.find(static_cast<std::uint32_t>(i));
                if (it != band_t_map.end()) {
                    const auto t = static_cast<double>(it->second);
                    deltas[i] = (smooth_band[i] * (1.0 - t)) + (direct[i] * t);
                } else {
                    deltas[i] = direct[i];
                }
            }
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "mhr_head_%02zu", m);
        base.identity.push_back(pack_full_mode(buf, deltas, nullptr));
    }

    std::unordered_map<std::string, std::vector<Vec3d>> expr_full_accum;
    for (const auto& [raw_name, raw_deltas] : ict.expressions) {
        const std::string norm = normalize_expression_name(raw_name);
        auto& dst = expr_full_accum[norm];
        if (dst.empty()) {
            dst.assign(ict.neutral.size(), Vec3d{});
        }
        for (std::size_t i = 0; i < raw_deltas.size() && i < dst.size(); ++i) {
            dst[i] = dst[i] + ict_sim.apply_linear(to_d(raw_deltas[i]));
        }
    }

    std::vector<std::string_view> all_expr_names = world::face_expression_names();
    for (const std::string_view extra : kExtraExpressions) {
        all_expr_names.push_back(extra);
    }

    const ModelSurface& tongue_surf = base.rest.meshes[0].surfaces[6];

    base.expressions.reserve(all_expr_names.size());
    for (const std::string_view ename : all_expr_names) {
        const std::string key(ename);
        const auto it = expr_full_accum.find(key);
        if (it != expr_full_accum.end()) {
            std::vector<Vec3d> seed(joined.positions.size(), Vec3d{});
            for (std::size_t i = 0; i < ict_n; ++i) {
                if (f_begin + i < it->second.size()) {
                    seed[joined.from_ict[i]] = it->second[f_begin + i];
                }
            }
            const std::vector<Vec3d> ext =
                harmonic_extend(joined_pts_d, joined.triangles, joined.positions.size(), ict_pinned,
                                seed, 400, pool);
            base.expressions.push_back(pack_full_mode(key, ext, &it->second));
        } else if (ename == "tongueOut") {
            FaceMode mode;
            mode.name = key;
            mode.sigma = 1.0F;
            double zmin = std::numeric_limits<double>::infinity();
            double zmax = -std::numeric_limits<double>::infinity();
            for (const auto& v : tongue_surf.vertices) {
                zmin = std::min(zmin, static_cast<double>(v.position[2]));
                zmax = std::max(zmax, static_cast<double>(v.position[2]));
            }
            const double dz = (zmax - zmin) > 1e-6 ? (zmax - zmin) : 1.0;
            for (std::size_t i = 0; i < tongue_surf.vertices.size(); ++i) {
                const double w = std::clamp(
                    (static_cast<double>(tongue_surf.vertices[i].position[2]) - zmin) / dz, 0.0,
                    1.0);
                const Vec3 cd = from_d_canonical({0.0, 0.0, 0.018 * w});
                if (to_float(cd.z) != 0.0F) {
                    mode.vertices.push_back(static_cast<std::uint32_t>(surface_starts[6] + i));
                    mode.offsets.push_back(cd);
                }
            }
            base.expressions.push_back(std::move(mode));
        } else {
            FaceMode mode;
            mode.name = key;
            mode.sigma = 1.0F;
            base.expressions.push_back(std::move(mode));
        }
    }

    const LandmarkAnchors anchors{
        .eye_l = lm_eye_l,
        .eye_r = lm_eye_r,
        .nose_tip = lm_pos_joined(30, {head_center.x, head_center.y, head_center.z + 0.10}),
        .mouth_l = lm_pos_joined(54, {mouth_c.x + 0.025, mouth_c.y, mouth_c.z}),
        .mouth_r = lm_pos_joined(48, {mouth_c.x - 0.025, mouth_c.y, mouth_c.z}),
        .chin = lm_chin,
        .brow_mid = (lm_pos_joined(21, {lm_eye_r.x, lm_eye_r.y + 0.02, lm_eye_r.z}) +
                     lm_pos_joined(22, {lm_eye_l.x, lm_eye_l.y + 0.02, lm_eye_l.z})) *
                    0.5,
        .tragus_l = tragus_l,
        .tragus_r = tragus_r,
        .face_height = std::max(0.14, skin_v_pos(base.landmarks[74]).y - lm_chin.y),
    };

    base.regions.reserve(base.vertex_count());
    for (const std::uint32_t jv : skin_to_joined) {
        base.regions.push_back(classify_landmark_region(joined_pts_d[jv], anchors));
    }
    for (std::size_t s = 1; s < base.rest.meshes[0].surfaces.size(); ++s) {
        const FaceRegion r = (s == 1 || s == 2 || s == 8 || s == 9 || s == 10 || s == 11 || s == 12)
                                 ? FaceRegion::Eyes
                                 : FaceRegion::Interior;
        base.regions.insert(base.regions.end(), base.rest.meshes[0].surfaces[s].vertices.size(), r);
    }

    base.region_sliders = build_region_sliders(base, pool);
    return base;
}

}
