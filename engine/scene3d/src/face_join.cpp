#include "slash/scene3d/face_join.hpp"

#include "slash/core/json.hpp"
#include "slash/core/linear.hpp"
#include "slash/core/math.hpp"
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

constexpr std::array<std::string_view, 11> kSurfaceNames = {
    "skin",   "eye_left", "eye_right", "teeth_upper",   "teeth_lower", "gums",
    "tongue", "mouth",    "tear_film", "eye_occlusion", "lash_strip",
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

Result<ParsedObj> parse_obj_raw(std::string_view text) {
    ParsedObj out;
    std::vector<Vec2> raw_uvs;
    std::vector<bool> uv_set;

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
                raw_uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(v)});
            }
        } else if (line[0] == 'f' && line[1] == ' ') {
            if (out.uvs.size() < out.positions.size()) {
                out.uvs.resize(out.positions.size(),
                               Vec2{static_cast<real_t>(0), static_cast<real_t>(0)});
                uv_set.resize(out.positions.size(), false);
            }
            std::istringstream iss(std::string(line.substr(2)));
            std::vector<std::uint32_t> face_verts;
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
                if (slash1 != std::string::npos) {
                    const std::size_t slash2 = tok.find('/', slash1 + 1);
                    const std::string_view vt_str =
                        slash2 == std::string::npos
                            ? std::string_view(tok).substr(slash1 + 1)
                            : std::string_view(tok).substr(slash1 + 1, slash2 - slash1 - 1);
                    const int vti = parse_obj_index(vt_str, static_cast<int>(raw_uvs.size()));
                    if (vti >= 0 && static_cast<std::size_t>(vti) < raw_uvs.size() &&
                        !uv_set[static_cast<std::size_t>(vi)]) {
                        out.uvs[static_cast<std::size_t>(vi)] =
                            raw_uvs[static_cast<std::size_t>(vti)];
                        uv_set[static_cast<std::size_t>(vi)] = true;
                    }
                }
                face_verts.push_back(static_cast<std::uint32_t>(vi));
            }
            for (std::size_t k = 1; k + 1 < face_verts.size(); ++k) {
                out.triangles.push_back({face_verts[0], face_verts[k], face_verts[k + 1]});
            }
        }
    }
    if (out.uvs.size() < out.positions.size()) {
        out.uvs.resize(out.positions.size(), Vec2{static_cast<real_t>(0), static_cast<real_t>(0)});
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

    [[nodiscard]] Vec3d apply(Vec3d p) const {
        const Vec3d sp = p * s;
        const double w = q[0];
        const double x = q[1];
        const double y = q[2];
        const double z = q[3];
        const Vec3d u{x, y, z};
        const Vec3d uv = cross_d(u, sp);
        const Vec3d uuv = cross_d(u, uv);
        const Vec3d rot = sp + (uv * (2.0 * w)) + (uuv * 2.0);
        return rot + t;
    }
};

Similarity fit_similarity_horn(const std::vector<Vec3d>& from, const std::vector<Vec3d>& to) {
    Similarity out;
    const std::size_t n = std::min(from.size(), to.size());
    if (n < 3) {
        return out;
    }
    Vec3d c_from{};
    Vec3d c_to{};
    for (std::size_t i = 0; i < n; ++i) {
        c_from = c_from + from[i];
        c_to = c_to + to[i];
    }
    const double inv_n = 1.0 / static_cast<double>(n);
    c_from = c_from * inv_n;
    c_to = c_to * inv_n;

    double sxx = 0.0;
    double sxy = 0.0;
    double sxz = 0.0;
    double syx = 0.0;
    double syy = 0.0;
    double syz = 0.0;
    double szx = 0.0;
    double szy = 0.0;
    double szz = 0.0;
    double var_from = 0.0;
    double var_to = 0.0;

    for (std::size_t i = 0; i < n; ++i) {
        const Vec3d a = from[i] - c_from;
        const Vec3d b = to[i] - c_to;
        var_from += dot_d(a, a);
        var_to += dot_d(b, b);
        sxx += a.x * b.x;
        sxy += a.x * b.y;
        sxz += a.x * b.z;
        syx += a.y * b.x;
        syy += a.y * b.y;
        syz += a.y * b.z;
        szx += a.z * b.x;
        szy += a.z * b.y;
        szz += a.z * b.z;
    }
    if (var_from <= 1e-18 || var_to <= 1e-18) {
        out.t = c_to - c_from;
        return out;
    }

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
    double num = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const Vec3d ra = unit_rot.apply(from[i] - c_from);
        const Vec3d b = to[i] - c_to;
        num += dot_d(ra, b);
    }
    out.s = num > 1e-12 ? (num / var_from) : std::sqrt(var_to / var_from);
    unit_rot.s = out.s;
    out.t = c_to - unit_rot.apply(c_from);
    return out;
}

std::vector<std::uint32_t>
extract_boundary_loop(const std::vector<std::array<std::uint32_t, 3>>& tris) {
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
    std::vector<std::uint32_t> best_loop;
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
        if (loop.size() > best_loop.size()) {
            best_loop = std::move(loop);
        }
    }
    return best_loop;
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

double dist_to_poly_xy(double px, double py, const std::vector<std::pair<double, double>>& poly) {
    double best = std::numeric_limits<double>::infinity();
    const std::size_t n = poly.size();
    for (std::size_t i = 0; i < n; ++i) {
        const auto [ax, ay] = poly[i];
        const auto [bx, by] = poly[(i + 1) % n];
        const double dx = bx - ax;
        const double dy = by - ay;
        const double len2 = (dx * dx) + (dy * dy);
        double t = len2 > 1e-18 ? (((px - ax) * dx) + ((py - ay) * dy)) / len2 : 0.0;
        t = std::clamp(t, 0.0, 1.0);
        const double cx = ax + (dx * t) - px;
        const double cy = ay + (dy * t) - py;
        best = std::min(best, std::sqrt((cx * cx) + (cy * cy)));
    }
    return best;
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
        const std::uint32_t a = remap[surf.indices[i + 0]];
        const std::uint32_t b = remap[surf.indices[i + 1]];
        const std::uint32_t c = remap[surf.indices[i + 2]];
        if (a != b && b != c && c != a) {
            out.triangles.push_back({a, b, c});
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

std::uint16_t map_bone_name(std::string_view name) {
    std::string lower;
    lower.reserve(name.size());
    for (const char c : name) {
        lower.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    }
    if (lower.find("neck") != std::string::npos || lower.find("spine") != std::string::npos ||
        lower.find("chest") != std::string::npos) {
        return 0;
    }
    if (lower.find("jaw") != std::string::npos || lower.find("chin") != std::string::npos) {
        return 2;
    }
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
    return 1;
}

std::vector<Vec3d> harmonic_extend(const std::vector<std::array<std::uint32_t, 3>>& triangles,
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
        const auto deg = static_cast<double>(adj[v].size());
        row_entries.emplace_back(static_cast<int>(r), deg > 0.0 ? deg : 1.0);
        for (const std::uint32_t nb : adj[v]) {
            if (free_id[nb] >= 0) {
                row_entries.emplace_back(free_id[nb], -1.0);
            } else {
                rhs[0][r] += values[nb].x;
                rhs[1][r] += values[nb].y;
                rhs[2][r] += values[nb].z;
            }
        }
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

FaceRegion classify_joined_region(Vec3d p, Vec3d center, double height) {
    const double rx = p.x - center.x;
    const double ry = p.y - center.y;
    const double rz = p.z - center.z;
    const double nh = height > 1e-4 ? height : 0.24;
    if (rz < -0.05 * nh) {
        return FaceRegion::Scalp;
    }
    if (ry > 0.30 * nh) {
        return FaceRegion::Scalp;
    }
    if (ry < -0.40 * nh) {
        return FaceRegion::Neck;
    }
    if (std::abs(rx) > 0.34 * nh) {
        return FaceRegion::Ears;
    }
    if (ry > 0.15 * nh) {
        return std::abs(rx) > 0.22 * nh ? FaceRegion::Temples : FaceRegion::Forehead;
    }
    if (ry > 0.06 * nh) {
        return std::abs(rx) > 0.22 * nh ? FaceRegion::Temples : FaceRegion::BrowRidge;
    }
    if (ry > -0.05 * nh && std::abs(rx) > 0.06 * nh && std::abs(rx) < 0.22 * nh) {
        return FaceRegion::Eyes;
    }
    if (ry > -0.15 * nh && std::abs(rx) <= 0.10 * nh) {
        return FaceRegion::Nose;
    }
    if (ry > -0.28 * nh && std::abs(rx) <= 0.14 * nh) {
        return FaceRegion::Mouth;
    }
    if (ry <= -0.28 * nh && std::abs(rx) <= 0.12 * nh) {
        return FaceRegion::Chin;
    }
    if (ry <= -0.18 * nh) {
        return FaceRegion::Jaw;
    }
    return FaceRegion::Cheeks;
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
    const auto& names = out.head.meshes[0].blend_shapes;
    for (const std::string& name : names) {
        if (name.starts_with("mhr_head_") || name.starts_with("head_") ||
            name.starts_with("identity")) {
            out.identity_names.push_back(name);
        }
    }
    if (out.identity_names.empty()) {
        out.identity_names = names;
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
    std::vector<Vec2> ict_uv(ict_n);
    for (std::size_t i = 0; i < ict_n; ++i) {
        ict_pos[i] = to_d(ict.neutral[f_begin + i]);
        ict_uv[i] = (f_begin + i) < ict.uvs.size() ? ict.uvs[f_begin + i] : Vec2{};
    }
    std::vector<std::array<std::uint32_t, 3>> ict_tris;
    for (const auto& t : ict.triangles) {
        if (t[0] >= f_begin && t[0] < f_end && t[1] >= f_begin && t[1] < f_end && t[2] >= f_begin &&
            t[2] < f_end) {
            ict_tris.push_back({t[0] - f_begin, t[1] - f_begin, t[2] - f_begin});
        }
    }
    if (ict_tris.empty()) {
        return make_error(ErrorCode::InvalidArgument, "ICT face submesh has no triangles");
    }

    const WeldedMesh mhr_welded = weld_surface(mhr.head.meshes[0].surfaces[0]);
    if (mhr_welded.triangles.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MHR mesh has no triangles");
    }

    std::vector<Vec3> mhr_pts_r(mhr_welded.positions.size());
    std::vector<std::uint32_t> mhr_idx_flat;
    mhr_idx_flat.reserve(mhr_welded.triangles.size() * 3);
    Vec3d mhr_center{};
    for (std::size_t i = 0; i < mhr_welded.positions.size(); ++i) {
        mhr_pts_r[i] = from_d(mhr_welded.positions[i]);
        mhr_center = mhr_center + mhr_welded.positions[i];
    }
    mhr_center = mhr_center * (1.0 / static_cast<double>(mhr_welded.positions.size()));
    for (const auto& t : mhr_welded.triangles) {
        mhr_idx_flat.push_back(t[0]);
        mhr_idx_flat.push_back(t[1]);
        mhr_idx_flat.push_back(t[2]);
    }
    const SurfaceTree mhr_tree(mhr_pts_r, mhr_idx_flat);

    std::vector<Vec3d> aligned_ict = ict_pos;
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
        const Similarity sim = fit_similarity_horn(src, dst);
        for (Vec3d& p : aligned_ict) {
            p = sim.apply(p);
        }
    }

    std::vector<std::uint32_t> ict_loop = extract_boundary_loop(ict_tris);
    if (ict_loop.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "ICT face mesh has no open boundary loop");
    }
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
    const double cut_margin = std::max(0.008, mean_ict_edge * 1.5);

    std::vector<std::array<std::uint32_t, 3>> kept_mhr_tris;
    for (const auto& t : mhr_welded.triangles) {
        const Vec3d c =
            (mhr_welded.positions[t[0]] + mhr_welded.positions[t[1]] + mhr_welded.positions[t[2]]) *
            (1.0 / 3.0);
        const bool front = c.z > mhr_center.z;
        const bool in_face = front && (point_in_poly_xy(c.x, c.y, ict_poly) ||
                                       dist_to_poly_xy(c.x, c.y, ict_poly) < cut_margin);
        if (!in_face) {
            kept_mhr_tris.push_back(t);
        }
    }

    auto prune_ears_and_components = [&]() {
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
            std::vector<std::array<std::uint32_t, 3>> next;
            next.reserve(kept_mhr_tris.size());
            for (const auto& t : kept_mhr_tris) {
                int boundary_edges = 0;
                const auto is_b = [&](std::uint32_t a, std::uint32_t b) {
                    return ec[a < b ? std::make_pair(a, b) : std::make_pair(b, a)] == 1;
                };
                boundary_edges += is_b(t[0], t[1]) ? 1 : 0;
                boundary_edges += is_b(t[1], t[2]) ? 1 : 0;
                boundary_edges += is_b(t[2], t[0]) ? 1 : 0;
                if (boundary_edges >= 2) {
                    changed = true;
                    continue;
                }
                next.push_back(t);
            }
            kept_mhr_tris = std::move(next);
        }
    };
    prune_ears_and_components();

    if (kept_mhr_tris.empty()) {
        return make_error(ErrorCode::InvalidArgument, "MHR cut left no skull triangles");
    }

    std::vector<std::uint32_t> mhr_loop = extract_boundary_loop(kept_mhr_tris);
    if (mhr_loop.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "cut MHR mesh has no open boundary loop");
    }
    if (signed_area_xy(mhr_loop, mhr_welded.positions) < 0.0) {
        std::ranges::reverse(mhr_loop);
    }

    std::size_t best_mhr_start = 0;
    double best_start_dist = std::numeric_limits<double>::infinity();
    const Vec3d& ict0 = aligned_ict[ict_loop[0]];
    for (std::size_t j = 0; j < mhr_loop.size(); ++j) {
        const double d = len_d(mhr_welded.positions[mhr_loop[j]] - ict0);
        if (d < best_start_dist) {
            best_start_dist = d;
            best_mhr_start = j;
        }
    }
    std::rotate(mhr_loop.begin(), mhr_loop.begin() + static_cast<std::ptrdiff_t>(best_mhr_start),
                mhr_loop.end());

    Joined out;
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
    const std::vector<double> mhr_arc = cumulative_arc(joined_mhr_loop, joined_pts_d);

    const auto sample_loop = [&](const std::vector<std::uint32_t>& loop,
                                 const std::vector<double>& arc, double s) -> Vec3d {
        const std::size_t n = loop.size();
        if (n == 0) {
            return Vec3d{};
        }
        const double sc = std::clamp(s, 0.0, 1.0);
        for (std::size_t k = 0; k < n; ++k) {
            if (sc <= arc[k + 1] || k + 1 == n) {
                const double span = arc[k + 1] - arc[k];
                const double u = span > 1e-12 ? std::clamp((sc - arc[k]) / span, 0.0, 1.0) : 0.0;
                const Vec3d& a = joined_pts_d[loop[k]];
                const Vec3d& b = joined_pts_d[loop[(k + 1) % n]];
                return (a * (1.0 - u)) + (b * u);
            }
        }
        return joined_pts_d[loop[0]];
    };

    const auto loop_angle = [&](Vec3d p) {
        return static_cast<double>(slash::atan2(static_cast<float>(p.y - ict_loop_center.y),
                                                static_cast<float>(p.x - ict_loop_center.x)));
    };
    const auto sample_by_angle = [&](const std::vector<std::uint32_t>& loop,
                                     double theta) -> Vec3d {
        const std::size_t n = loop.size();
        if (n == 0) {
            return Vec3d{};
        }
        std::size_t best_k = 0;
        double best_diff = 1e9;
        for (std::size_t k = 0; k < n; ++k) {
            double d = std::abs(loop_angle(joined_pts_d[loop[k]]) - theta);
            if (d > std::numbers::pi) {
                d = (2.0 * std::numbers::pi) - d;
            }
            if (d < best_diff) {
                best_diff = d;
                best_k = k;
            }
        }
        const std::size_t prev_k = (best_k + n - 1) % n;
        const std::size_t next_k = (best_k + 1) % n;
        return (joined_pts_d[loop[prev_k]] * 0.25) + (joined_pts_d[loop[best_k]] * 0.5) +
               (joined_pts_d[loop[next_k]] * 0.25);
    };

    const std::size_t ni = joined_ict_loop.size();
    const std::size_t nj = joined_mhr_loop.size();

    std::vector<std::vector<std::uint32_t>> ring_loops;
    std::vector<std::vector<double>> ring_arcs;
    ring_loops.push_back(joined_ict_loop);
    ring_arcs.push_back(ict_arc);

    std::vector<std::size_t> ring_sizes;
    {
        std::size_t cur = ni;
        while (cur > nj * 2 && cur >= 16) {
            cur = (cur + 1) / 2;
            ring_sizes.push_back(cur);
        }
        if (ring_sizes.empty()) {
            ring_sizes.push_back(std::max<std::size_t>(6, (ni + nj) / 2));
        }
    }
    const int rings = static_cast<int>(ring_sizes.size()) + 1;

    for (std::size_t r = 0; r < ring_sizes.size(); ++r) {
        const double frac = static_cast<double>(r + 1) / static_cast<double>(rings);
        const std::size_t count_r = ring_sizes[r];
        std::vector<std::uint32_t> ring;
        ring.reserve(count_r);
        for (std::size_t k = 0; k < count_r; ++k) {
            const double s = static_cast<double>(k) / static_cast<double>(count_r);
            const Vec3d p0 = sample_loop(joined_ict_loop, ict_arc, s);
            const Vec3d p1 = sample_by_angle(joined_mhr_loop, loop_angle(p0));
            const Vec3d mid = (p0 * (1.0 - frac)) + (p1 * frac);
            const auto vidx = static_cast<std::uint32_t>(out.positions.size());
            out.positions.push_back(from_d(mid));
            joined_pts_d.push_back(mid);
            out.band.push_back(vidx);
            ring.push_back(vidx);
        }
        ring_arcs.push_back(cumulative_arc(ring, joined_pts_d));
        ring_loops.push_back(std::move(ring));
    }
    ring_loops.push_back(joined_mhr_loop);
    ring_arcs.push_back(mhr_arc);

    const std::size_t band_tri_begin = out.triangles.size();
    struct BandTriUv {
        std::array<double, 3> s{};
        std::array<double, 3> t{};
    };
    std::vector<BandTriUv> band_uv_data;

    const auto ring_count = static_cast<std::size_t>(rings);
    for (std::size_t r = 0; r < ring_count; ++r) {
        const auto& loop_a = ring_loops[r];
        const auto& loop_b = ring_loops[r + 1];
        const auto& arc_a = ring_arcs[r];
        const auto& arc_b = ring_arcs[r + 1];
        const double t0 = static_cast<double>(r) / static_cast<double>(rings);
        const double t1 = static_cast<double>(r + 1) / static_cast<double>(rings);
        const std::size_t na = loop_a.size();
        const std::size_t nb = loop_b.size();
        if (na == 0 || nb == 0) {
            continue;
        }

        std::size_t i = 0;
        std::size_t j = 0;
        while (i < na || j < nb) {
            const std::uint32_t ui = loop_a[i % na];
            const std::uint32_t ui1 = loop_a[(i + 1) % na];
            const std::uint32_t vj = loop_b[j % nb];
            const std::uint32_t vj1 = loop_b[(j + 1) % nb];
            bool advance_i = false;
            if (j == nb) {
                advance_i = true;
            } else if (i == na) {
                advance_i = false;
            } else {
                advance_i = len_d(joined_pts_d[ui1] - joined_pts_d[vj]) <=
                            len_d(joined_pts_d[ui] - joined_pts_d[vj1]);
            }
            if (advance_i) {
                out.triangles.push_back({ui1, ui, vj});
                band_uv_data.push_back({{arc_a[i + 1], arc_a[i], arc_b[j]}, {t0, t0, t1}});
                ++i;
            } else {
                out.triangles.push_back({ui, vj, vj1});
                band_uv_data.push_back({{arc_a[i], arc_b[j], arc_b[j + 1]}, {t0, t1, t1}});
                ++j;
            }
        }
    }

    std::set<std::uint32_t> fixed_border(joined_ict_loop.begin(), joined_ict_loop.end());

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
        if (is_band[v]) {
            continue;
        }
        double min_d = std::numeric_limits<double>::infinity();
        for (const std::uint32_t b : joined_mhr_loop) {
            min_d = std::min(min_d, len_d(joined_pts_d[v] - joined_pts_d[b]));
        }
        if (min_d <= 0.020) {
            is_band[v] = true;
            out.band.push_back(v);
        }
    }

    std::vector<std::vector<std::uint32_t>> adj(out.positions.size());
    for (const auto& t : out.triangles) {
        adj[t[0]].push_back(t[1]);
        adj[t[0]].push_back(t[2]);
        adj[t[1]].push_back(t[0]);
        adj[t[1]].push_back(t[2]);
        adj[t[2]].push_back(t[0]);
        adj[t[2]].push_back(t[1]);
    }
    for (const std::uint32_t v : out.band) {
        for (const std::uint32_t nb : adj[v]) {
            if (!is_band[nb] && !fixed_border.contains(nb)) {
                fixed_border.insert(v);
                break;
            }
        }
    }
    for (int step = 0; step < 10; ++step) {
        std::vector<Vec3d> next = joined_pts_d;
        for (const std::uint32_t v : out.band) {
            if (fixed_border.contains(v) || adj[v].empty()) {
                continue;
            }
            Vec3d avg{};
            for (const std::uint32_t nb : adj[v]) {
                avg = avg + joined_pts_d[nb];
            }
            avg = avg * (1.0 / static_cast<double>(adj[v].size()));
            next[v] = (joined_pts_d[v] * 0.5) + (avg * 0.5);
        }
        joined_pts_d = std::move(next);
    }
    for (std::size_t v = 0; v < out.positions.size(); ++v) {
        out.positions[v] = from_d(joined_pts_d[v]);
    }

    out.uv_triangles.resize(out.triangles.size());

    double ict_u_min = std::numeric_limits<double>::infinity();
    double ict_u_max = -std::numeric_limits<double>::infinity();
    double ict_v_min = std::numeric_limits<double>::infinity();
    double ict_v_max = -std::numeric_limits<double>::infinity();
    for (const Vec2& uv : ict_uv) {
        ict_u_min = std::min(ict_u_min, static_cast<double>(uv.x));
        ict_u_max = std::max(ict_u_max, static_cast<double>(uv.x));
        ict_v_min = std::min(ict_v_min, static_cast<double>(uv.y));
        ict_v_max = std::max(ict_v_max, static_cast<double>(uv.y));
    }
    const double ict_du = (ict_u_max - ict_u_min) > 1e-6 ? (ict_u_max - ict_u_min) : 1.0;
    const double ict_dv = (ict_v_max - ict_v_min) > 1e-6 ? (ict_v_max - ict_v_min) : 1.0;
    for (std::size_t v = 0; v < ict_n; ++v) {
        const double u = 0.02 + (0.54 * ((static_cast<double>(ict_uv[v].x) - ict_u_min) / ict_du));
        const double vv = 0.02 + (0.96 * ((static_cast<double>(ict_uv[v].y) - ict_v_min) / ict_dv));
        out.uvs.push_back({static_cast<real_t>(u), static_cast<real_t>(vv)});
    }
    for (std::size_t ti = 0; ti < ict_tri_count; ++ti) {
        out.uv_triangles[ti] = out.triangles[ti];
    }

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

    xatlas::SetPrint(nullptr, false);
    xatlas::Atlas* atlas = xatlas::Create();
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
    xatlas::PackOptions pack_opts;
    pack_opts.padding = 8;
    pack_opts.resolution = 2048;
    pack_opts.rotateCharts = false;
    pack_opts.rotateChartsToAxis = false;
    xatlas::Generate(atlas, chart_opts, pack_opts);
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

Result<FaceBase> build_face_base(const IctData& ict, const MhrData& mhr, jobs::Pool* pool) {
    auto joined_res = join_heads(ict, mhr);
    if (!joined_res) {
        return joined_res.error();
    }
    const Joined& joined = joined_res.value();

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

    for (std::size_t b = 0; b < kHeadBones.size(); ++b) {
        ModelNode node;
        node.name = std::string(kHeadBones[b]);
        if (b == 0) {
            node.parent = -1;
        } else if (b == 1) {
            node.parent = 0;
        } else {
            node.parent = 1;
        }
        base.rest.nodes.push_back(std::move(node));
    }
    ModelSkin skin_def;
    skin_def.name = "head_skin";
    skin_def.joints = {0, 1, 2, 3, 4};
    skin_def.inverse_binds.assign(5, world::Affine3D{});
    base.rest.skins.push_back(std::move(skin_def));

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
            const std::string_view jname = node_idx < mhr.head.nodes.size()
                                               ? std::string_view(mhr.head.nodes[node_idx].name)
                                               : std::string_view("Head");
            mhr_joint_map.push_back(map_bone_name(jname));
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

    const double er = std::max(0.010, head_height * 0.055);
    const Vec3d eye_l{head_center.x + (head_height * 0.14), head_center.y + (head_height * 0.05),
                      head_center.z + (head_height * 0.34)};
    const Vec3d eye_r{head_center.x - (head_height * 0.14), head_center.y + (head_height * 0.05),
                      head_center.z + (head_height * 0.34)};
    const Vec3d mouth_c{head_center.x, head_center.y - (head_height * 0.18),
                        head_center.z + (head_height * 0.30)};

    mesh.surfaces.push_back(make_ellipsoid_part(eye_l, {er, er, er}, 1, 6, 8, 3));
    mesh.surfaces.push_back(make_ellipsoid_part(eye_r, {er, er, er}, 2, 6, 8, 4));
    mesh.surfaces.push_back(make_ellipsoid_part({mouth_c.x, mouth_c.y + 0.005, mouth_c.z + 0.010},
                                                {0.022, 0.005, 0.014}, 3, 4, 6, 1));
    mesh.surfaces.push_back(make_ellipsoid_part({mouth_c.x, mouth_c.y - 0.005, mouth_c.z + 0.008},
                                                {0.020, 0.005, 0.013}, 4, 4, 6, 2));
    mesh.surfaces.push_back(make_ellipsoid_part({mouth_c.x, mouth_c.y, mouth_c.z + 0.004},
                                                {0.024, 0.010, 0.016}, 5, 4, 6, 1));
    mesh.surfaces.push_back(make_ellipsoid_part({mouth_c.x, mouth_c.y - 0.006, mouth_c.z - 0.004},
                                                {0.016, 0.006, 0.020}, 6, 4, 6, 2));

    ModelSurface mouth_surf;
    mouth_surf.material = 7;
    constexpr int kMouthRings = 8;
    constexpr int kMouthSegs = 12;
    const double lip_z = mouth_c.z + 0.024;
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
            const Vec3d nrm = norm_d({-cs.x, -cs.y, 0.25});
            mouth_surf.vertices.push_back(make_vertex_rgba(
                pos, nrm, Vec2{static_cast<real_t>(s) / kMouthSegs, static_cast<real_t>(depth_t)}));
            VertexWeights vw{};
            vw.joints[0] = 1;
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
    std::vector<Vec3> mouth_occ_pts;
    std::vector<std::uint32_t> mouth_occ_idx;
    mouth_occ_pts.reserve(mouth_surf.vertices.size());
    for (const auto& v : mouth_surf.vertices) {
        mouth_occ_pts.push_back({static_cast<real_t>(v.position[0]),
                                 static_cast<real_t>(v.position[1]),
                                 static_cast<real_t>(v.position[2])});
    }
    mouth_occ_idx = mouth_surf.indices;
    const SurfaceTree mouth_tree(mouth_occ_pts, mouth_occ_idx);

    const auto bake_mouth_ao = [&](ModelSurface& surf) {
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
                if (!hit && dir.z > 0.0) {
                    ++escaped;
                }
            }
            const double depth_fade = std::clamp(1.0 - ((lip_z - p.z) / 0.036), 0.08, 1.0);
            const double ao =
                std::clamp((0.35 * (static_cast<double>(escaped) / static_cast<double>(kRays))) +
                               (0.65 * depth_fade),
                           0.05, 1.0);
            const auto c = static_cast<std::uint8_t>(std::llround(ao * 255.0));
            surf.vertices[vi].rgba = {c, c, c, 255};
        }
    };
    bake_mouth_ao(mouth_surf);
    bake_mouth_ao(mesh.surfaces[5]);
    bake_mouth_ao(mesh.surfaces[6]);
    mesh.surfaces.push_back(std::move(mouth_surf));

    mesh.surfaces.push_back(
        make_ellipsoid_part({eye_l.x, eye_l.y - (er * 0.4), eye_l.z + (er * 0.85)},
                            {er * 0.6, er * 0.1, er * 0.1}, 8, 3, 4, 1));
    mesh.surfaces.push_back(make_ellipsoid_part({eye_l.x, eye_l.y, eye_l.z + (er * 0.92)},
                                                {er * 0.85, er * 0.6, er * 0.15}, 9, 3, 4, 1));
    mesh.surfaces.push_back(
        make_ellipsoid_part({eye_l.x, eye_l.y + (er * 0.5), eye_l.z + (er * 0.95)},
                            {er * 0.8, er * 0.08, er * 0.12}, 10, 3, 4, 1));

    base.rest.meshes.push_back(std::move(mesh));
    ModelPart part;
    part.node = "head";
    part.mesh = 0;
    part.skin = 0;
    base.rest.parts.push_back(std::move(part));

    const std::size_t ict_n = joined.from_ict.size();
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

    const auto pack_skin_mode = [&](std::string name, const std::vector<Vec3d>& joined_deltas) {
        FaceMode mode;
        mode.name = std::move(name);
        mode.sigma = 1.0F;
        for (std::size_t sv = 0; sv < skin_to_joined.size(); ++sv) {
            const Vec3d& d = joined_deltas[skin_to_joined[sv]];
            if (dot_d(d, d) > 1e-14) {
                mode.vertices.push_back(static_cast<std::uint32_t>(sv));
                mode.offsets.push_back(from_d(d));
            }
        }
        return mode;
    };

    const std::uint32_t f_begin = ict.parts.face.first;
    for (std::size_t m = 0; m < ict.identity.size(); ++m) {
        std::vector<Vec3d> seed(joined.positions.size(), Vec3d{});
        for (std::size_t i = 0; i < ict_n; ++i) {
            if (f_begin + i < ict.identity[m].size()) {
                seed[joined.from_ict[i]] = to_d(ict.identity[m][f_begin + i]);
            }
        }
        const std::vector<Vec3d> ext =
            harmonic_extend(joined.triangles, joined.positions.size(), ict_pinned, seed, 400, pool);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "ict_%03zu", m);
        base.identity.push_back(pack_skin_mode(buf, ext));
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
            for (std::size_t i = 0; i < joined.positions.size(); ++i) {
                if (const auto hit = mhr_tree.closest(joined.positions[i]); hit) {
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
                    deltas[i] = d;
                }
            }
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "mhr_head_%02zu", m);
        base.identity.push_back(pack_skin_mode(buf, deltas));
    }

    std::unordered_map<std::string, std::vector<Vec3d>> expr_accum;
    for (const auto& [raw_name, raw_deltas] : ict.expressions) {
        const std::string norm = normalize_expression_name(raw_name);
        auto& dst = expr_accum[norm];
        if (dst.empty()) {
            dst.assign(joined.positions.size(), Vec3d{});
        }
        for (std::size_t i = 0; i < ict_n; ++i) {
            if (f_begin + i < raw_deltas.size()) {
                dst[joined.from_ict[i]] = dst[joined.from_ict[i]] + to_d(raw_deltas[f_begin + i]);
            }
        }
    }

    std::vector<std::string_view> all_expr_names = world::face_expression_names();
    for (const std::string_view extra : kExtraExpressions) {
        all_expr_names.push_back(extra);
    }

    std::size_t tongue_start = 0;
    for (std::size_t s = 0; s < 6; ++s) {
        tongue_start += base.rest.meshes[0].surfaces[s].vertices.size();
    }
    const ModelSurface& tongue_surf = base.rest.meshes[0].surfaces[6];

    base.expressions.reserve(all_expr_names.size());
    for (const std::string_view ename : all_expr_names) {
        const std::string key(ename);
        const auto it = expr_accum.find(key);
        if (it != expr_accum.end()) {
            const std::vector<Vec3d> ext = harmonic_extend(
                joined.triangles, joined.positions.size(), ict_pinned, it->second, 400, pool);
            base.expressions.push_back(pack_skin_mode(key, ext));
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
                if (w > 1e-5) {
                    mode.vertices.push_back(static_cast<std::uint32_t>(tongue_start + i));
                    mode.offsets.push_back(Vec3{static_cast<real_t>(0), static_cast<real_t>(0),
                                                static_cast<real_t>(0.018 * w)});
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

    base.landmarks.reserve(76);
    for (std::size_t i = 0; i < 68; ++i) {
        const std::uint32_t raw = ict.multipie[i];
        const std::uint32_t local =
            (raw >= f_begin && raw < f_begin + ict_n) ? (raw - f_begin) : 0U;
        base.landmarks.push_back(joined_first_skin[joined.from_ict[local]]);
    }
    const auto extreme_vertex = [&](const auto& score) -> std::uint32_t {
        std::uint32_t best = 0;
        double best_s = -std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < joined_pts_d.size(); ++i) {
            const double sc = score(joined_pts_d[i]);
            if (sc > best_s) {
                best_s = sc;
                best = joined_first_skin[i];
            }
        }
        return best;
    };
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return p.x; }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return -p.x; }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return p.x + (0.5 * p.y); }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return -p.x + (0.5 * p.y); }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return p.x - (0.5 * p.y); }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return -p.x - (0.5 * p.y); }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return p.y; }));
    base.landmarks.push_back(extreme_vertex([](Vec3d p) { return -p.z; }));

    base.regions.reserve(base.vertex_count());
    for (const std::uint32_t jv : skin_to_joined) {
        base.regions.push_back(classify_joined_region(joined_pts_d[jv], head_center, head_height));
    }
    for (std::size_t s = 1; s < base.rest.meshes[0].surfaces.size(); ++s) {
        const FaceRegion r = (s == 1 || s == 2 || s == 8 || s == 9 || s == 10)
                                 ? FaceRegion::Eyes
                                 : FaceRegion::Interior;
        base.regions.insert(base.regions.end(), base.rest.meshes[0].surfaces[s].vertices.size(), r);
    }

    return base;
}

}
