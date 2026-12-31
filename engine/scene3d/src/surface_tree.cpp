#include "slash/scene3d/surface_tree.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>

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
Vec3d cross_d(Vec3d a, Vec3d b) {
    return {(a.y * b.z) - (a.z * b.y), (a.z * b.x) - (a.x * b.z), (a.x * b.y) - (a.y * b.x)};
}

double axis_dist(double p, double lo, double hi) {
    if (p < lo) {
        return lo - p;
    }
    if (p > hi) {
        return p - hi;
    }
    return 0.0;
}

double box_dist_sq(const double min_b[3], const double max_b[3], Vec3d p) {
    const double dx = axis_dist(p.x, min_b[0], max_b[0]);
    const double dy = axis_dist(p.y, min_b[1], max_b[1]);
    const double dz = axis_dist(p.z, min_b[2], max_b[2]);
    return (dx * dx) + (dy * dy) + (dz * dz);
}

bool ray_box(const double min_b[3], const double max_b[3], Vec3d origin, Vec3d dir, double t_max,
             double& out_t_near) {
    double tmin = 0.0;
    double tmax = t_max;
    const double o[3] = {origin.x, origin.y, origin.z};
    const double d[3] = {dir.x, dir.y, dir.z};
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1e-18) {
            if (o[axis] < min_b[axis] || o[axis] > max_b[axis]) {
                return false;
            }
            continue;
        }
        const double inv = 1.0 / d[axis];
        double t0 = (min_b[axis] - o[axis]) * inv;
        double t1 = (max_b[axis] - o[axis]) * inv;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        if (tmin > tmax) {
            return false;
        }
    }
    out_t_near = tmin;
    return true;
}

void closest_on_segment(Vec3d a, Vec3d b, Vec3d p, Vec3d& out_point, double& out_t) {
    const Vec3d ab = b - a;
    const double len2 = dot_d(ab, ab);
    if (len2 <= 1e-30) {
        out_point = a;
        out_t = 0.0;
        return;
    }
    out_t = std::clamp(dot_d(p - a, ab) / len2, 0.0, 1.0);
    out_point = a + (ab * out_t);
}

void closest_on_triangle(Vec3d a, Vec3d b, Vec3d c, Vec3d p, Vec3d& out_point, Vec3d& out_bary) {
    const Vec3d ab = b - a;
    const Vec3d ac = c - a;
    const Vec3d area_vec = cross_d(ab, ac);
    if (dot_d(area_vec, area_vec) <= 1e-30) {
        Vec3d p_ab{};
        Vec3d p_bc{};
        Vec3d p_ca{};
        double t_ab = 0.0;
        double t_bc = 0.0;
        double t_ca = 0.0;
        closest_on_segment(a, b, p, p_ab, t_ab);
        closest_on_segment(b, c, p, p_bc, t_bc);
        closest_on_segment(c, a, p, p_ca, t_ca);
        const double d_ab = dot_d(p_ab - p, p_ab - p);
        const double d_bc = dot_d(p_bc - p, p_bc - p);
        const double d_ca = dot_d(p_ca - p, p_ca - p);
        if (d_ab <= d_bc && d_ab <= d_ca) {
            out_point = p_ab;
            out_bary = {1.0 - t_ab, t_ab, 0.0};
        } else if (d_bc <= d_ca) {
            out_point = p_bc;
            out_bary = {0.0, 1.0 - t_bc, t_bc};
        } else {
            out_point = p_ca;
            out_bary = {t_ca, 0.0, 1.0 - t_ca};
        }
        return;
    }
    const Vec3d ap = p - a;
    const double d1 = dot_d(ab, ap);
    const double d2 = dot_d(ac, ap);
    if (d1 <= 0.0 && d2 <= 0.0) {
        out_point = a;
        out_bary = {1.0, 0.0, 0.0};
        return;
    }
    const Vec3d bp = p - b;
    const double d3 = dot_d(ab, bp);
    const double d4 = dot_d(ac, bp);
    if (d3 >= 0.0 && d4 <= d3) {
        out_point = b;
        out_bary = {0.0, 1.0, 0.0};
        return;
    }
    const double vc = (d1 * d4) - (d3 * d2);
    if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
        const double v = d1 / (d1 - d3);
        out_point = a + (ab * v);
        out_bary = {1.0 - v, v, 0.0};
        return;
    }
    const Vec3d cp = p - c;
    const double d5 = dot_d(ab, cp);
    const double d6 = dot_d(ac, cp);
    if (d6 >= 0.0 && d5 <= d6) {
        out_point = c;
        out_bary = {0.0, 0.0, 1.0};
        return;
    }
    const double vb = (d5 * d2) - (d1 * d6);
    if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
        const double w = d2 / (d2 - d6);
        out_point = a + (ac * w);
        out_bary = {1.0 - w, 0.0, w};
        return;
    }
    const double va = (d3 * d6) - (d5 * d4);
    if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        out_point = b + ((c - b) * w);
        out_bary = {0.0, 1.0 - w, w};
        return;
    }
    const double denom = 1.0 / (va + vb + vc);
    const double v = vb * denom;
    const double w = vc * denom;
    out_point = a + (ab * v) + (ac * w);
    out_bary = {1.0 - v - w, v, w};
}

}

SurfaceTree::SurfaceTree(std::span<const Vec3> positions, std::span<const std::uint32_t> indices)
    : positions_(positions.begin(), positions.end()), indices_(indices.begin(), indices.end()) {
    const std::size_t tri_count = indices_.size() / 3;
    if (tri_count == 0 || positions_.empty()) {
        return;
    }
    order_.reserve(tri_count);
    for (std::size_t t = 0; t < tri_count; ++t) {
        const std::uint32_t i0 = indices_[(t * 3) + 0];
        const std::uint32_t i1 = indices_[(t * 3) + 1];
        const std::uint32_t i2 = indices_[(t * 3) + 2];
        if (i0 < positions_.size() && i1 < positions_.size() && i2 < positions_.size()) {
            order_.push_back(static_cast<std::uint32_t>(t));
        }
    }
    if (order_.empty()) {
        return;
    }
    nodes_.reserve(order_.size() * 2);
    build(0, static_cast<std::uint32_t>(order_.size()));
}

std::uint32_t SurfaceTree::build(std::uint32_t begin, std::uint32_t end) {
    const auto node_idx = static_cast<std::uint32_t>(nodes_.size());
    nodes_.emplace_back();

    double bmin[3] = {std::numeric_limits<double>::infinity(),
                      std::numeric_limits<double>::infinity(),
                      std::numeric_limits<double>::infinity()};
    double bmax[3] = {-std::numeric_limits<double>::infinity(),
                      -std::numeric_limits<double>::infinity(),
                      -std::numeric_limits<double>::infinity()};
    double cmin[3] = {bmin[0], bmin[1], bmin[2]};
    double cmax[3] = {bmax[0], bmax[1], bmax[2]};

    for (std::uint32_t i = begin; i < end; ++i) {
        const std::uint32_t tri = order_[i];
        const Vec3d p0 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 0]]);
        const Vec3d p1 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 1]]);
        const Vec3d p2 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 2]]);
        const double xs[3] = {p0.x, p1.x, p2.x};
        const double ys[3] = {p0.y, p1.y, p2.y};
        const double zs[3] = {p0.z, p1.z, p2.z};
        for (int k = 0; k < 3; ++k) {
            bmin[0] = std::min(bmin[0], xs[k]);
            bmax[0] = std::max(bmax[0], xs[k]);
            bmin[1] = std::min(bmin[1], ys[k]);
            bmax[1] = std::max(bmax[1], ys[k]);
            bmin[2] = std::min(bmin[2], zs[k]);
            bmax[2] = std::max(bmax[2], zs[k]);
        }
        const double cx = (p0.x + p1.x + p2.x) / 3.0;
        const double cy = (p0.y + p1.y + p2.y) / 3.0;
        const double cz = (p0.z + p1.z + p2.z) / 3.0;
        cmin[0] = std::min(cmin[0], cx);
        cmax[0] = std::max(cmax[0], cx);
        cmin[1] = std::min(cmin[1], cy);
        cmax[1] = std::max(cmax[1], cy);
        cmin[2] = std::min(cmin[2], cz);
        cmax[2] = std::max(cmax[2], cz);
    }

    for (int k = 0; k < 3; ++k) {
        nodes_[node_idx].min[k] = bmin[k];
        nodes_[node_idx].max[k] = bmax[k];
    }

    const std::uint32_t count = end - begin;
    if (count <= 4) {
        nodes_[node_idx].first = begin;
        nodes_[node_idx].count = count;
        return node_idx;
    }

    int axis = 0;
    double best_ext = cmax[0] - cmin[0];
    for (int k = 1; k < 3; ++k) {
        const double ext = cmax[k] - cmin[k];
        if (ext > best_ext) {
            best_ext = ext;
            axis = k;
        }
    }

    const auto centroid = [&](std::uint32_t tri) {
        const Vec3d p0 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 0]]);
        const Vec3d p1 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 1]]);
        const Vec3d p2 = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 2]]);
        if (axis == 0) {
            return (p0.x + p1.x + p2.x) / 3.0;
        }
        if (axis == 1) {
            return (p0.y + p1.y + p2.y) / 3.0;
        }
        return (p0.z + p1.z + p2.z) / 3.0;
    };

    const std::uint32_t mid = begin + (count / 2);
    std::nth_element(order_.begin() + static_cast<std::ptrdiff_t>(begin),
                     order_.begin() + static_cast<std::ptrdiff_t>(mid),
                     order_.begin() + static_cast<std::ptrdiff_t>(end),
                     [&](std::uint32_t lhs, std::uint32_t rhs) {
                         const double cl = centroid(lhs);
                         const double cr = centroid(rhs);
                         if (cl != cr) {
                             return cl < cr;
                         }
                         return lhs < rhs;
                     });

    const std::uint32_t left = build(begin, mid);
    const std::uint32_t right = build(mid, end);
    nodes_[node_idx].left = left;
    nodes_[node_idx].right = right;
    return node_idx;
}

std::optional<SurfaceHit> SurfaceTree::closest(Vec3 p, double max_distance) const {
    if (nodes_.empty() || max_distance < 0.0) {
        return std::nullopt;
    }
    const Vec3d pd = to_d(p);
    double best_d2 = std::isinf(max_distance) ? std::numeric_limits<double>::infinity()
                                              : (max_distance * max_distance);
    bool found = false;
    std::uint32_t best_tri = 0;
    Vec3d best_pt{};
    Vec3d best_bary{};

    std::array<std::uint32_t, 64> stack{};
    std::size_t top = 0;
    stack[top++] = 0;

    while (top > 0) {
        const Node& node = nodes_[stack[--top]];
        if (box_dist_sq(node.min, node.max, pd) > best_d2) {
            continue;
        }
        if (node.count > 0) {
            for (std::uint32_t i = 0; i < node.count; ++i) {
                const std::uint32_t tri = order_[node.first + i];
                const Vec3d a = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 0]]);
                const Vec3d b = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 1]]);
                const Vec3d c = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 2]]);
                Vec3d pt{};
                Vec3d bary{};
                closest_on_triangle(a, b, c, pd, pt, bary);
                const Vec3d diff = pt - pd;
                const double d2 = dot_d(diff, diff);
                if (d2 < best_d2 || (d2 == best_d2 && (!found || tri < best_tri))) {
                    best_d2 = d2;
                    best_tri = tri;
                    best_pt = pt;
                    best_bary = bary;
                    found = true;
                }
            }
            continue;
        }
        const double dl = box_dist_sq(nodes_[node.left].min, nodes_[node.left].max, pd);
        const double dr = box_dist_sq(nodes_[node.right].min, nodes_[node.right].max, pd);
        if (dl <= dr) {
            if (dr <= best_d2 && top < stack.size()) {
                stack[top++] = node.right;
            }
            if (dl <= best_d2 && top < stack.size()) {
                stack[top++] = node.left;
            }
        } else {
            if (dl <= best_d2 && top < stack.size()) {
                stack[top++] = node.left;
            }
            if (dr <= best_d2 && top < stack.size()) {
                stack[top++] = node.right;
            }
        }
    }

    if (!found) {
        return std::nullopt;
    }
    SurfaceHit hit;
    hit.triangle = best_tri;
    hit.barycentric = from_d(best_bary);
    hit.point = from_d(best_pt);
    hit.distance = std::sqrt(best_d2);
    return hit;
}

std::optional<SurfaceHit> SurfaceTree::ray(Vec3 origin, Vec3 direction, double max_distance) const {
    if (nodes_.empty() || max_distance < 0.0) {
        return std::nullopt;
    }
    const Vec3d orig = to_d(origin);
    const Vec3d raw_dir = to_d(direction);
    const double dir_len = std::sqrt(dot_d(raw_dir, raw_dir));
    if (dir_len <= 1e-18) {
        return std::nullopt;
    }
    const Vec3d dir = raw_dir * (1.0 / dir_len);

    double best_t = max_distance;
    bool found = false;
    std::uint32_t best_tri = 0;
    Vec3d best_pt{};
    Vec3d best_bary{};

    std::array<std::uint32_t, 64> stack{};
    std::size_t top = 0;
    double root_near = 0.0;
    if (ray_box(nodes_[0].min, nodes_[0].max, orig, dir, best_t, root_near)) {
        stack[top++] = 0;
    }

    while (top > 0) {
        const Node& node = nodes_[stack[--top]];
        if (node.count > 0) {
            for (std::uint32_t i = 0; i < node.count; ++i) {
                const std::uint32_t tri = order_[node.first + i];
                const Vec3d a = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 0]]);
                const Vec3d b = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 1]]);
                const Vec3d c = to_d(positions_[indices_[(static_cast<std::size_t>(tri) * 3) + 2]]);
                const Vec3d e1 = b - a;
                const Vec3d e2 = c - a;
                const Vec3d h = cross_d(dir, e2);
                const double det = dot_d(e1, h);
                if (std::abs(det) < 1e-15) {
                    continue;
                }
                const double inv_det = 1.0 / det;
                const Vec3d s = orig - a;
                const double u = inv_det * dot_d(s, h);
                if (u < -1e-12 || u > 1.0 + 1e-12) {
                    continue;
                }
                const Vec3d q = cross_d(s, e1);
                const double v = inv_det * dot_d(dir, q);
                if (v < -1e-12 || u + v > 1.0 + 1e-12) {
                    continue;
                }
                const double t = inv_det * dot_d(e2, q);
                if (t < 0.0 || t > best_t) {
                    continue;
                }
                if (t < best_t || (t == best_t && (!found || tri < best_tri))) {
                    best_t = t;
                    best_tri = tri;
                    best_pt = orig + (dir * t);
                    best_bary = {1.0 - u - v, u, v};
                    found = true;
                }
            }
            continue;
        }
        double tl = 0.0;
        double tr = 0.0;
        const bool hl =
            ray_box(nodes_[node.left].min, nodes_[node.left].max, orig, dir, best_t, tl);
        const bool hr =
            ray_box(nodes_[node.right].min, nodes_[node.right].max, orig, dir, best_t, tr);
        if (hl && hr) {
            if (tl <= tr) {
                if (top < stack.size()) {
                    stack[top++] = node.right;
                }
                if (top < stack.size()) {
                    stack[top++] = node.left;
                }
            } else {
                if (top < stack.size()) {
                    stack[top++] = node.left;
                }
                if (top < stack.size()) {
                    stack[top++] = node.right;
                }
            }
        } else if (hl && top < stack.size()) {
            stack[top++] = node.left;
        } else if (hr && top < stack.size()) {
            stack[top++] = node.right;
        }
    }

    if (!found) {
        return std::nullopt;
    }
    SurfaceHit hit;
    hit.triangle = best_tri;
    hit.barycentric = from_d(best_bary);
    hit.point = from_d(best_pt);
    hit.distance = best_t;
    return hit;
}

}
