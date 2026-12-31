#include "bake_rays.hpp"

#include "slash/core/linear.hpp"
#include "slash/scene3d/cleanup.hpp"
#include "slash/scene3d/face_fit.hpp"
#include "slash/scene3d/surface_tree.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <mikktspace.h>
#include <string>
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

std::uint8_t to_unorm8(double v) {
    return static_cast<std::uint8_t>(std::llround(std::clamp(v, 0.0, 1.0) * 255.0));
}

std::uint16_t to_unorm16(double v) {
    return static_cast<std::uint16_t>(std::llround(std::clamp(v, 0.0, 1.0) * 65535.0));
}

bool has_rgba_pixels(const render::Image& img) {
    return img.width > 0 && img.height > 0 &&
           img.pixels.size() >=
               static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4U;
}

bool has_gray16(const render::Gray16& img) {
    return img.width > 0 && img.height > 0 &&
           img.values.size() >=
               static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height);
}

std::array<double, 4> sample_rgba_bilinear(const render::Image& img, double u, double v) {
    if (!has_rgba_pixels(img)) {
        return {0.0, 0.0, 0.0, 1.0};
    }
    const auto w = static_cast<double>(img.width);
    const auto h = static_cast<double>(img.height);
    const double x = std::clamp(u, 0.0, 1.0) * w - 0.5;
    const double y = std::clamp(v, 0.0, 1.0) * h - 0.5;
    const auto x0 = static_cast<int>(std::floor(x));
    const auto y0 = static_cast<int>(std::floor(y));
    const double fx = x - static_cast<double>(x0);
    const double fy = y - static_cast<double>(y0);
    const auto fetch = [&](int ix, int iy) -> std::array<double, 4> {
        const auto cx =
            static_cast<std::size_t>(std::clamp(ix, 0, static_cast<int>(img.width) - 1));
        const auto cy =
            static_cast<std::size_t>(std::clamp(iy, 0, static_cast<int>(img.height) - 1));
        const std::size_t off = ((cy * static_cast<std::size_t>(img.width)) + cx) * 4U;
        return {
            static_cast<double>(img.pixels[off + 0]) / 255.0,
            static_cast<double>(img.pixels[off + 1]) / 255.0,
            static_cast<double>(img.pixels[off + 2]) / 255.0,
            static_cast<double>(img.pixels[off + 3]) / 255.0,
        };
    };
    const auto p00 = fetch(x0, y0);
    const auto p10 = fetch(x0 + 1, y0);
    const auto p01 = fetch(x0, y0 + 1);
    const auto p11 = fetch(x0 + 1, y0 + 1);
    std::array<double, 4> out{};
    for (std::size_t c = 0; c < 4; ++c) {
        const double top = p00[c] + (fx * (p10[c] - p00[c]));
        const double bot = p01[c] + (fx * (p11[c] - p01[c]));
        out[c] = top + (fy * (bot - top));
    }
    return out;
}

double sample_gray16_bilinear(const render::Gray16& img, double u, double v) {
    if (!has_gray16(img)) {
        return 0.5;
    }
    const auto w = static_cast<double>(img.width);
    const auto h = static_cast<double>(img.height);
    const double x = std::clamp(u, 0.0, 1.0) * w - 0.5;
    const double y = std::clamp(v, 0.0, 1.0) * h - 0.5;
    const auto x0 = static_cast<int>(std::floor(x));
    const auto y0 = static_cast<int>(std::floor(y));
    const double fx = x - static_cast<double>(x0);
    const double fy = y - static_cast<double>(y0);
    const auto fetch = [&](int ix, int iy) -> double {
        const auto cx =
            static_cast<std::size_t>(std::clamp(ix, 0, static_cast<int>(img.width) - 1));
        const auto cy =
            static_cast<std::size_t>(std::clamp(iy, 0, static_cast<int>(img.height) - 1));
        return static_cast<double>(img.values[(cy * static_cast<std::size_t>(img.width)) + cx]) /
               65535.0;
    };
    const double top = fetch(x0, y0) + (fx * (fetch(x0 + 1, y0) - fetch(x0, y0)));
    const double bot = fetch(x0, y0 + 1) + (fx * (fetch(x0 + 1, y0 + 1) - fetch(x0, y0 + 1)));
    return top + (fy * (bot - top));
}

double sample_disp_rgba(const render::Image& img, double u, double v) {
    const auto rgba = sample_rgba_bilinear(img, u, v);
    return rgba[0];
}

std::vector<Vec3> recompute_normals(std::span<const Vec3> positions,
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

template <typename SampleFn>
Result<ScanMesh> subdivide_and_displace(const ScanMesh& scan, const SampleFn& sample_fn,
                                        double scale_m, double mid, int levels) {
    if (scan.positions.empty() || scan.indices.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is empty");
    }
    if (levels < 0 || levels > 5) {
        return make_error(ErrorCode::InvalidArgument, "subdivision levels must be in [0, 5]");
    }
    if (scan.uvs.size() != scan.positions.size()) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is missing UVs for displacement");
    }

    ScanMesh cur = scan;
    if (cur.normals.size() != cur.positions.size()) {
        cur.normals = recompute_normals(cur.positions, cur.indices);
    }

    for (int lvl = 0; lvl < levels; ++lvl) {
        ScanMesh next;
        next.positions = cur.positions;
        next.uvs = cur.uvs;
        next.normals = cur.normals;
        next.indices.reserve(cur.indices.size() * 4U);

        std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> edge_mid;
        const auto midpoint = [&](std::uint32_t a, std::uint32_t b) -> std::uint32_t {
            const auto key = std::make_pair(std::min(a, b), std::max(a, b));
            const auto [it, inserted] =
                edge_mid.try_emplace(key, static_cast<std::uint32_t>(next.positions.size()));
            if (inserted) {
                next.positions.push_back(
                    to_r((to_d(cur.positions[a]) + to_d(cur.positions[b])) * 0.5));
                next.uvs.push_back(
                    {static_cast<real_t>(0.5 * (static_cast<double>(cur.uvs[a].x) +
                                                static_cast<double>(cur.uvs[b].x))),
                     static_cast<real_t>(0.5 * (static_cast<double>(cur.uvs[a].y) +
                                                static_cast<double>(cur.uvs[b].y)))});
                next.normals.push_back(
                    to_r(normalize3(to_d(cur.normals[a]) + to_d(cur.normals[b]))));
            }
            return it->second;
        };

        for (std::size_t i = 0; i + 2 < cur.indices.size(); i += 3) {
            const std::uint32_t a = cur.indices[i + 0];
            const std::uint32_t b = cur.indices[i + 1];
            const std::uint32_t c = cur.indices[i + 2];
            if (a >= cur.positions.size() || b >= cur.positions.size() ||
                c >= cur.positions.size()) {
                continue;
            }
            const std::uint32_t ab = midpoint(a, b);
            const std::uint32_t bc = midpoint(b, c);
            const std::uint32_t ca = midpoint(c, a);
            next.indices.push_back(a);
            next.indices.push_back(ab);
            next.indices.push_back(ca);
            next.indices.push_back(ab);
            next.indices.push_back(b);
            next.indices.push_back(bc);
            next.indices.push_back(ca);
            next.indices.push_back(bc);
            next.indices.push_back(c);
            next.indices.push_back(ab);
            next.indices.push_back(bc);
            next.indices.push_back(ca);
        }
        cur = std::move(next);
    }

    if (scale_m != 0.0) {
        cur.normals = recompute_normals(cur.positions, cur.indices);
        Vec3d lo = to_d(cur.positions[0]);
        Vec3d hi = lo;
        for (const Vec3& p : cur.positions) {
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
        std::vector<std::size_t> v_to_weld(cur.positions.size(), 0);
        std::vector<double> disp_sum;
        std::vector<std::size_t> disp_cnt;
        disp_sum.reserve(cur.positions.size());
        disp_cnt.reserve(cur.positions.size());
        for (std::size_t i = 0; i < cur.positions.size(); ++i) {
            const Vec3d p = to_d(cur.positions[i]);
            const WeldKey key = {std::llround(p.x * inv_weld), std::llround(p.y * inv_weld),
                                 std::llround(p.z * inv_weld)};
            const auto [it, inserted] = weld_map.try_emplace(key, disp_sum.size());
            if (inserted) {
                disp_sum.push_back(0.0);
                disp_cnt.push_back(0U);
            }
            v_to_weld[i] = it->second;
            const double val =
                sample_fn(static_cast<double>(cur.uvs[i].x), static_cast<double>(cur.uvs[i].y));
            disp_sum[it->second] += (val - mid) * scale_m;
            ++disp_cnt[it->second];
        }
        for (std::size_t i = 0; i < cur.positions.size(); ++i) {
            const std::size_t w = v_to_weld[i];
            const double disp = disp_sum[w] / static_cast<double>(disp_cnt[w]);
            cur.positions[i] = to_r(to_d(cur.positions[i]) + (to_d(cur.normals[i]) * disp));
        }
        cur.normals = recompute_normals(cur.positions, cur.indices);
    }
    return cur;
}

struct MikkMesh {
    std::span<const Vec3> positions;
    std::span<const Vec3> normals;
    std::span<const Vec2> uvs;
    std::span<const std::uint32_t> indices;
    std::vector<std::array<float, 4>> corner_tangents;
};

int mikk_num_faces(const SMikkTSpaceContext* ctx) {
    const auto* m = static_cast<const MikkMesh*>(ctx->m_pUserData);
    return static_cast<int>(m->indices.size() / 3U);
}

int mikk_num_verts(const SMikkTSpaceContext* /*ctx*/, int /*face*/) {
    return 3;
}

void mikk_pos(const SMikkTSpaceContext* ctx, float out[], int face, int vert) {
    const auto* m = static_cast<const MikkMesh*>(ctx->m_pUserData);
    const Vec3 p = m->positions[m->indices[(static_cast<std::size_t>(face) * 3U) +
                                           static_cast<std::size_t>(vert)]];
    out[0] = to_float(p.x);
    out[1] = to_float(p.y);
    out[2] = to_float(p.z);
}

void mikk_norm(const SMikkTSpaceContext* ctx, float out[], int face, int vert) {
    const auto* m = static_cast<const MikkMesh*>(ctx->m_pUserData);
    const Vec3 n = m->normals[m->indices[(static_cast<std::size_t>(face) * 3U) +
                                         static_cast<std::size_t>(vert)]];
    out[0] = to_float(n.x);
    out[1] = to_float(n.y);
    out[2] = to_float(n.z);
}

void mikk_uv(const SMikkTSpaceContext* ctx, float out[], int face, int vert) {
    const auto* m = static_cast<const MikkMesh*>(ctx->m_pUserData);
    const Vec2 uv =
        m->uvs[m->indices[(static_cast<std::size_t>(face) * 3U) + static_cast<std::size_t>(vert)]];
    out[0] = to_float(uv.x);
    out[1] = to_float(uv.y);
}

void mikk_set_tangent(const SMikkTSpaceContext* ctx, const float tangent[], float sign, int face,
                      int vert) {
    auto* m = static_cast<MikkMesh*>(ctx->m_pUserData);
    const std::size_t corner =
        (static_cast<std::size_t>(face) * 3U) + static_cast<std::size_t>(vert);
    m->corner_tangents[corner] = {tangent[0], tangent[1], tangent[2], sign};
}

std::vector<std::array<float, 4>> compute_corner_tangents(std::span<const Vec3> positions,
                                                          std::span<const Vec3> normals,
                                                          std::span<const Vec2> uvs,
                                                          std::span<const std::uint32_t> indices) {
    MikkMesh mesh{
        .positions = positions,
        .normals = normals,
        .uvs = uvs,
        .indices = indices,
        .corner_tangents =
            std::vector<std::array<float, 4>>(indices.size(), {1.0F, 0.0F, 0.0F, 1.0F}),
    };
    SMikkTSpaceInterface cb{};
    cb.m_getNumFaces = mikk_num_faces;
    cb.m_getNumVerticesOfFace = mikk_num_verts;
    cb.m_getPosition = mikk_pos;
    cb.m_getNormal = mikk_norm;
    cb.m_getTexCoord = mikk_uv;
    cb.m_setTSpaceBasic = mikk_set_tangent;
    const SMikkTSpaceContext ctx{.m_pInterface = &cb, .m_pUserData = &mesh};
    genTangSpaceDefault(&ctx);
    return mesh.corner_tangents;
}

void dilate_rgba(render::Image& img, const std::vector<std::uint8_t>& covered_in, int passes) {
    const int w = static_cast<int>(img.width);
    const int h = static_cast<int>(img.height);
    std::vector<std::uint8_t> covered = covered_in;
    std::vector<std::uint8_t> queued(covered.size(), 0);
    std::vector<std::size_t> frontier;

    constexpr std::array<std::pair<int, int>, 8> kDirs = {{
        {-1, 0},
        {1, 0},
        {0, -1},
        {0, 1},
        {-1, -1},
        {1, -1},
        {-1, 1},
        {1, 1},
    }};

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                             static_cast<std::size_t>(x);
            if (covered[idx] == 0) {
                continue;
            }
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] == 0 && queued[nidx] == 0) {
                    queued[nidx] = 1;
                    frontier.push_back(nidx);
                }
            }
        }
    }

    std::vector<std::pair<std::size_t, std::array<std::uint8_t, 4>>> updates;
    std::vector<std::size_t> next_frontier;
    for (int p = 0; p < passes && !frontier.empty(); ++p) {
        updates.clear();
        updates.reserve(frontier.size());
        next_frontier.clear();
        for (const std::size_t idx : frontier) {
            const int x = static_cast<int>(idx % static_cast<std::size_t>(w));
            const int y = static_cast<int>(idx / static_cast<std::size_t>(w));
            int count = 0;
            std::array<int, 4> sum = {0, 0, 0, 0};
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] != 0) {
                    for (std::size_t c = 0; c < 4; ++c) {
                        sum[c] += img.pixels[(nidx * 4U) + c];
                    }
                    ++count;
                }
            }
            if (count > 0) {
                std::array<std::uint8_t, 4> px{};
                for (std::size_t c = 0; c < 4; ++c) {
                    px[c] = static_cast<std::uint8_t>((sum[c] + (count / 2)) / count);
                }
                updates.emplace_back(idx, px);
            }
        }
        for (const auto& [idx, px] : updates) {
            covered[idx] = 1;
            for (std::size_t c = 0; c < 4; ++c) {
                img.pixels[(idx * 4U) + c] = px[c];
            }
        }
        for (const auto& [idx, px] : updates) {
            (void)px;
            const int x = static_cast<int>(idx % static_cast<std::size_t>(w));
            const int y = static_cast<int>(idx / static_cast<std::size_t>(w));
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] == 0 && queued[nidx] == 0) {
                    queued[nidx] = 1;
                    next_frontier.push_back(nidx);
                }
            }
        }
        frontier.swap(next_frontier);
    }
}

void dilate_gray16(render::Gray16& img, const std::vector<std::uint8_t>& covered_in, int passes) {
    const int w = static_cast<int>(img.width);
    const int h = static_cast<int>(img.height);
    std::vector<std::uint8_t> covered = covered_in;
    std::vector<std::uint8_t> queued(covered.size(), 0);
    std::vector<std::size_t> frontier;

    constexpr std::array<std::pair<int, int>, 8> kDirs = {{
        {-1, 0},
        {1, 0},
        {0, -1},
        {0, 1},
        {-1, -1},
        {1, -1},
        {-1, 1},
        {1, 1},
    }};

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const auto idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w)) +
                             static_cast<std::size_t>(x);
            if (covered[idx] == 0) {
                continue;
            }
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] == 0 && queued[nidx] == 0) {
                    queued[nidx] = 1;
                    frontier.push_back(nidx);
                }
            }
        }
    }

    std::vector<std::pair<std::size_t, std::uint16_t>> updates;
    std::vector<std::size_t> next_frontier;
    for (int p = 0; p < passes && !frontier.empty(); ++p) {
        updates.clear();
        updates.reserve(frontier.size());
        next_frontier.clear();
        for (const std::size_t idx : frontier) {
            const int x = static_cast<int>(idx % static_cast<std::size_t>(w));
            const int y = static_cast<int>(idx / static_cast<std::size_t>(w));
            int count = 0;
            std::uint64_t sum = 0;
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] != 0) {
                    sum += img.values[nidx];
                    ++count;
                }
            }
            if (count > 0) {
                updates.emplace_back(
                    idx, static_cast<std::uint16_t>((sum + static_cast<std::uint64_t>(count / 2)) /
                                                    static_cast<std::uint64_t>(count)));
            }
        }
        for (const auto& [idx, val] : updates) {
            covered[idx] = 1;
            img.values[idx] = val;
        }
        for (const auto& [idx, val] : updates) {
            (void)val;
            const int x = static_cast<int>(idx % static_cast<std::size_t>(w));
            const int y = static_cast<int>(idx / static_cast<std::size_t>(w));
            for (const auto& [dx, dy] : kDirs) {
                const int nx = x + dx;
                const int ny = y + dy;
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) {
                    continue;
                }
                const auto nidx = (static_cast<std::size_t>(ny) * static_cast<std::size_t>(w)) +
                                  static_cast<std::size_t>(nx);
                if (covered[nidx] == 0 && queued[nidx] == 0) {
                    queued[nidx] = 1;
                    next_frontier.push_back(nidx);
                }
            }
        }
        frontier.swap(next_frontier);
    }
}

std::uint64_t splitmix64(std::uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

std::array<double, 3> raster_barycentric_fixed(double ax, double ay, double bx, double by,
                                               double cx, double cy, double px, double py) {
    constexpr double kScale = 65536.0;
    const std::int64_t fax = std::llround(ax * kScale);
    const std::int64_t fay = std::llround(ay * kScale);
    const std::int64_t fbx = std::llround(bx * kScale);
    const std::int64_t fby = std::llround(by * kScale);
    const std::int64_t fcx = std::llround(cx * kScale);
    const std::int64_t fcy = std::llround(cy * kScale);
    const std::int64_t fpx = std::llround(px * kScale);
    const std::int64_t fpy = std::llround(py * kScale);

    const auto edge = [](std::int64_t x0, std::int64_t y0, std::int64_t x1, std::int64_t y1,
                         std::int64_t x, std::int64_t y) -> double {
        const auto dx1 = static_cast<double>(x1 - x0);
        const auto dy1 = static_cast<double>(y1 - y0);
        const auto dx = static_cast<double>(x - x0);
        const auto dy = static_cast<double>(y - y0);
        return (dx * dy1) - (dy * dx1);
    };
    const double area = edge(fax, fay, fbx, fby, fcx, fcy);
    if (std::abs(area) < 1e-6) {
        return {-1.0, -1.0, -1.0};
    }
    const double inv = 1.0 / area;
    const double w0 = edge(fbx, fby, fcx, fcy, fpx, fpy) * inv;
    const double w1 = edge(fcx, fcy, fax, fay, fpx, fpy) * inv;
    const double w2 = 1.0 - w0 - w1;
    return {w0, w1, w2};
}

}

Result<ScanMesh> displace_scan(const ScanMesh& scan, const render::Image& displacement,
                               double scale_m, double mid, int levels) {
    if (scale_m != 0.0 && !has_rgba_pixels(displacement)) {
        return make_error(ErrorCode::InvalidArgument, "displacement image has no pixels");
    }
    return subdivide_and_displace(
        scan, [&](double u, double v) { return sample_disp_rgba(displacement, u, v); }, scale_m,
        mid, levels);
}

Result<ScanMesh> displace_scan(const ScanMesh& scan, const render::Gray16& displacement,
                               double scale_m, double mid, int levels) {
    if (scale_m != 0.0 && !has_gray16(displacement)) {
        return make_error(ErrorCode::InvalidArgument, "displacement gray16 image has no pixels");
    }
    return subdivide_and_displace(
        scan, [&](double u, double v) { return sample_gray16_bilinear(displacement, u, v); },
        scale_m, mid, levels);
}

double estimate_displacement_scale(const ScanMesh& scan, const ScanMaps& maps) {
    const bool have_g16 = has_gray16(maps.displacement_16);
    const bool have_rgba = has_rgba_pixels(maps.displacement);
    if (!has_rgba_pixels(maps.normal) || (!have_g16 && !have_rgba)) {
        return 0.0;
    }
    if (scan.positions.empty() || scan.indices.size() < 3 ||
        scan.uvs.size() != scan.positions.size()) {
        return 0.0;
    }

    const std::vector<Vec3> normals = scan.normals.size() == scan.positions.size()
                                          ? scan.normals
                                          : recompute_normals(scan.positions, scan.indices);
    const std::vector<std::array<float, 4>> tangents =
        compute_corner_tangents(scan.positions, normals, scan.uvs, scan.indices);

    const std::uint32_t disp_w = have_g16 ? maps.displacement_16.width : maps.displacement.width;
    const std::uint32_t disp_h = have_g16 ? maps.displacement_16.height : maps.displacement.height;
    if (disp_w < 3 || disp_h < 3) {
        return 0.0;
    }
    const double du = 1.0 / static_cast<double>(disp_w);
    const double dv = 1.0 / static_cast<double>(disp_h);
    const auto sample_d = [&](double u, double v) -> double {
        return have_g16 ? sample_gray16_bilinear(maps.displacement_16, u, v)
                        : sample_disp_rgba(maps.displacement, u, v);
    };

    const std::size_t tri_count = scan.indices.size() / 3U;
    std::vector<double> pred;
    std::vector<double> obs;
    pred.reserve(8192);
    obs.reserve(8192);

    constexpr std::size_t kSamples = 4096;
    for (std::size_t k = 0; k < kSamples; ++k) {
        const std::uint64_t h0 = splitmix64(static_cast<std::uint64_t>(k) * 3U + 1U);
        const std::uint64_t h1 = splitmix64(static_cast<std::uint64_t>(k) * 3U + 2U);
        const std::uint64_t h2 = splitmix64(static_cast<std::uint64_t>(k) * 3U + 3U);
        const auto tri = static_cast<std::size_t>(h0 % tri_count);
        double r1 = static_cast<double>(h1 & 0xFFFFFFFFU) / 4294967296.0;
        double r2 = static_cast<double>(h2 & 0xFFFFFFFFU) / 4294967296.0;
        if (r1 + r2 > 1.0) {
            r1 = 1.0 - r1;
            r2 = 1.0 - r2;
        }
        const double w0 = 1.0 - r1 - r2;
        const double w1 = r1;
        const double w2 = r2;

        const std::uint32_t i0 = scan.indices[(tri * 3U) + 0];
        const std::uint32_t i1 = scan.indices[(tri * 3U) + 1];
        const std::uint32_t i2 = scan.indices[(tri * 3U) + 2];
        const Vec3d p0 = to_d(scan.positions[i0]);
        const Vec3d p1 = to_d(scan.positions[i1]);
        const Vec3d p2 = to_d(scan.positions[i2]);

        const auto u0 = static_cast<double>(scan.uvs[i0].x);
        const auto v0 = static_cast<double>(scan.uvs[i0].y);
        const auto u1 = static_cast<double>(scan.uvs[i1].x);
        const auto v1 = static_cast<double>(scan.uvs[i1].y);
        const auto u2 = static_cast<double>(scan.uvs[i2].x);
        const auto v2 = static_cast<double>(scan.uvs[i2].y);

        const double du1 = u1 - u0;
        const double dv1 = v1 - v0;
        const double du2 = u2 - u0;
        const double dv2 = v2 - v0;
        const double det_uv = (du1 * dv2) - (du2 * dv1);
        if (std::abs(det_uv) < 1e-12) {
            continue;
        }

        const Vec3d e1 = p1 - p0;
        const Vec3d e2 = p2 - p0;
        const Vec3d dp_du = ((e1 * dv2) - (e2 * dv1)) * (1.0 / det_uv);
        const Vec3d dp_dv = ((e2 * du1) - (e1 * du2)) * (1.0 / det_uv);

        const Vec3d n = normalize3((to_d(normals[i0]) * w0) + (to_d(normals[i1]) * w1) +
                                   (to_d(normals[i2]) * w2));
        const auto& t0 = tangents[(tri * 3U) + 0];
        const auto& t1 = tangents[(tri * 3U) + 1];
        const auto& t2 = tangents[(tri * 3U) + 2];
        Vec3d t{
            (static_cast<double>(t0[0]) * w0) + (static_cast<double>(t1[0]) * w1) +
                (static_cast<double>(t2[0]) * w2),
            (static_cast<double>(t0[1]) * w0) + (static_cast<double>(t1[1]) * w1) +
                (static_cast<double>(t2[1]) * w2),
            (static_cast<double>(t0[2]) * w0) + (static_cast<double>(t1[2]) * w1) +
                (static_cast<double>(t2[2]) * w2),
        };
        t = normalize3(t - (n * dot3(n, t)));
        const double sign = t0[3] < 0.0F ? -1.0 : 1.0;
        const Vec3d b = normalize3(cross3(n, t) * sign);

        const double j00 = dot3(dp_du, t);
        const double j01 = dot3(dp_dv, t);
        const double j10 = dot3(dp_du, b);
        const double j11 = dot3(dp_dv, b);
        const double det_j = (j00 * j11) - (j01 * j10);
        if (std::abs(det_j) < 1e-12) {
            continue;
        }

        const double u = (u0 * w0) + (u1 * w1) + (u2 * w2);
        const double v = (v0 * w0) + (v1 * w1) + (v2 * w2);
        if (u <= du || u >= 1.0 - du || v <= dv || v >= 1.0 - dv) {
            continue;
        }

        const double dd_du = (sample_d(u + du, v) - sample_d(u - du, v)) / (2.0 * du);
        const double dd_dv = (sample_d(u, v + dv) - sample_d(u, v - dv)) / (2.0 * dv);
        const double dd_dt = ((j11 * dd_du) - (j10 * dd_dv)) / det_j;
        const double dd_db = ((-j01 * dd_du) + (j00 * dd_dv)) / det_j;
        if ((dd_dt * dd_dt) + (dd_db * dd_db) < 1e-6) {
            continue;
        }

        const auto nrgba = sample_rgba_bilinear(maps.normal, u, v);
        const double nx = (nrgba[0] * 2.0) - 1.0;
        const double ny = (nrgba[1] * 2.0) - 1.0;
        const double nz = (nrgba[2] * 2.0) - 1.0;
        if (nz < 0.25) {
            continue;
        }

        pred.push_back(-dd_dt);
        obs.push_back(nx / nz);
        pred.push_back(-dd_db);
        obs.push_back(ny / nz);
    }

    if (pred.empty()) {
        return 0.0;
    }
    const double denom = ordered_dot(pred, pred);
    if (denom <= 1e-12) {
        return 0.0;
    }
    const double scale = ordered_dot(pred, obs) / denom;
    return std::max(0.0, scale);
}

Result<BakedMaps> bake_face_maps(const FaceBase& base, std::span<const Vec3> fitted,
                                 const ScanMesh& scan, const ScanMaps& maps,
                                 const FaceBakeOptions& options, jobs::Pool* pool) {
    if (options.size < 16 || options.size > 8192) {
        return make_error(ErrorCode::InvalidArgument,
                          "bake size must be between 16 and 8192 pixels");
    }
    if ((options.size & (options.size - 1)) != 0) {
        return make_error(ErrorCode::InvalidArgument, "bake size must be a power of two");
    }
    if (options.cast_mm <= 0.0 || !std::isfinite(options.cast_mm)) {
        return make_error(ErrorCode::InvalidArgument, "cast_mm must be positive");
    }
    if (base.rest.meshes.empty() || base.rest.meshes[0].surfaces.empty()) {
        return make_error(ErrorCode::InvalidArgument, "face base has no skin surface");
    }
    const ModelSurface& skin = base.rest.meshes[0].surfaces[0];
    if (fitted.size() < skin.vertices.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "fitted vertex array is smaller than base skin");
    }
    if (scan.positions.empty() || scan.indices.size() < 3) {
        return make_error(ErrorCode::InvalidArgument, "scan mesh is empty");
    }

    render::Image albedo_src = maps.albedo;
    if (options.delight && has_rgba_pixels(albedo_src) &&
        scan.uvs.size() == scan.positions.size()) {
        Model temp_model;
        ModelImage img;
        img.image = albedo_src;
        temp_model.images.push_back(std::move(img));

        ModelMaterial mat;
        mat.name = "scan";
        mat.albedo_image = 0;
        temp_model.materials.push_back(std::move(mat));

        ModelSurface surf;
        surf.material = 0;
        surf.vertices.resize(scan.positions.size());
        for (std::size_t i = 0; i < scan.positions.size(); ++i) {
            surf.vertices[i].position = {to_float(scan.positions[i].x),
                                         to_float(scan.positions[i].y),
                                         to_float(scan.positions[i].z)};
            if (i < scan.normals.size()) {
                surf.vertices[i].normal = {to_float(scan.normals[i].x), to_float(scan.normals[i].y),
                                           to_float(scan.normals[i].z)};
            }
            surf.vertices[i].uv = {to_float(scan.uvs[i].x), to_float(scan.uvs[i].y)};
        }
        surf.indices = scan.indices;
        ModelMesh mesh;
        mesh.name = "scan";
        mesh.surfaces.push_back(std::move(surf));
        temp_model.meshes.push_back(std::move(mesh));

        ModelPart part;
        part.node = "scan";
        part.mesh = 0;
        temp_model.parts.push_back(std::move(part));

        const ModelReader empty_reader = [](std::string_view /*path*/) -> Result<std::string> {
            return make_error(ErrorCode::NotFound, "unused");
        };
        auto delit = delight_textures(temp_model, empty_reader, 1.0F);
        if (!delit) {
            return delit.error();
        }
        if (!temp_model.images.empty() && has_rgba_pixels(temp_model.images[0].image)) {
            albedo_src = std::move(temp_model.images[0].image);
        }
    }

    ScanMesh detail_scan = scan;
    if (detail_scan.normals.size() != detail_scan.positions.size()) {
        detail_scan.normals = recompute_normals(detail_scan.positions, detail_scan.indices);
    }
    double disp_scale = maps.displacement_scale_m;
    if (!(disp_scale > 0.0) &&
        (has_gray16(maps.displacement_16) || has_rgba_pixels(maps.displacement)) &&
        has_rgba_pixels(maps.normal)) {
        disp_scale = estimate_displacement_scale(scan, maps);
    }
    const bool displaced =
        disp_scale > 0.0 &&
        (has_gray16(maps.displacement_16) || has_rgba_pixels(maps.displacement)) &&
        scan.uvs.size() == scan.positions.size();
    if (displaced) {
        const std::size_t scan_tris = scan.indices.size() / 3U;
        const int levels = scan_tris > 60000U ? 1 : 2;
        auto sub = has_gray16(maps.displacement_16)
                       ? displace_scan(detail_scan, maps.displacement_16, disp_scale,
                                       maps.displacement_mid, levels)
                       : displace_scan(detail_scan, maps.displacement, disp_scale,
                                       maps.displacement_mid, levels);
        if (!sub) {
            return sub.error();
        }
        detail_scan = std::move(sub).value();
    }

    const SurfaceTree scan_tree(detail_scan.positions, detail_scan.indices);
    const bool use_scan_normal_map = !displaced && has_rgba_pixels(maps.normal) &&
                                     detail_scan.uvs.size() == detail_scan.positions.size();
    const std::vector<std::array<float, 4>> scan_tangents =
        use_scan_normal_map ? compute_corner_tangents(detail_scan.positions, detail_scan.normals,
                                                      detail_scan.uvs, detail_scan.indices)
                            : std::vector<std::array<float, 4>>{};

    const std::size_t vcount = skin.vertices.size();
    std::vector<Vec3> base_pos(fitted.begin(),
                               fitted.begin() + static_cast<std::ptrdiff_t>(vcount));
    std::vector<Vec2> base_uv(vcount);
    for (std::size_t i = 0; i < vcount; ++i) {
        base_uv[i] = {static_cast<real_t>(skin.vertices[i].uv[0]),
                      static_cast<real_t>(skin.vertices[i].uv[1])};
    }
    const std::vector<Vec3> base_nrm = recompute_normals(base_pos, skin.indices);
    const std::vector<std::array<float, 4>> base_tangents =
        compute_corner_tangents(base_pos, base_nrm, base_uv, skin.indices);

    const auto size = static_cast<std::uint32_t>(options.size);
    const std::size_t texels = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);

    std::vector<std::int32_t> owner(texels, -1);
    std::vector<std::array<float, 3>> bary(texels);

    const std::size_t tri_count = skin.indices.size() / 3U;
    for (std::size_t tri = 0; tri < tri_count; ++tri) {
        const std::uint32_t i0 = skin.indices[(tri * 3U) + 0];
        const std::uint32_t i1 = skin.indices[(tri * 3U) + 1];
        const std::uint32_t i2 = skin.indices[(tri * 3U) + 2];
        const double ax = static_cast<double>(base_uv[i0].x) * static_cast<double>(size);
        const double ay = static_cast<double>(base_uv[i0].y) * static_cast<double>(size);
        const double bx = static_cast<double>(base_uv[i1].x) * static_cast<double>(size);
        const double by = static_cast<double>(base_uv[i1].y) * static_cast<double>(size);
        const double cx = static_cast<double>(base_uv[i2].x) * static_cast<double>(size);
        const double cy = static_cast<double>(base_uv[i2].y) * static_cast<double>(size);

        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}))));
        const int x1 = std::min(static_cast<int>(size) - 1,
                                static_cast<int>(std::ceil(std::max({ax, bx, cx}))));
        const int y1 = std::min(static_cast<int>(size) - 1,
                                static_cast<int>(std::ceil(std::max({ay, by, cy}))));

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const auto w =
                    raster_barycentric_fixed(ax, ay, bx, by, cx, cy, static_cast<double>(x) + 0.5,
                                             static_cast<double>(y) + 0.5);
                if (w[0] < -1e-5 || w[1] < -1e-5 || w[2] < -1e-5) {
                    continue;
                }
                const std::size_t at =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(size)) +
                    static_cast<std::size_t>(x);
                if (owner[at] < 0) {
                    owner[at] = static_cast<std::int32_t>(tri);
                    bary[at] = {static_cast<float>(w[0]), static_cast<float>(w[1]),
                                static_cast<float>(w[2])};
                }
            }
        }
    }

    BakedMaps out;
    out.albedo.width = size;
    out.albedo.height = size;
    out.albedo.srgb = true;
    out.albedo.pixels.assign(texels * 4U, 0);

    out.normal.width = size;
    out.normal.height = size;
    out.normal.srgb = false;
    out.normal.pixels.assign(texels * 4U, 0);

    out.roughness.width = size;
    out.roughness.height = size;
    out.roughness.srgb = false;
    out.roughness.pixels.assign(texels * 4U, 0);

    out.displacement.width = size;
    out.displacement.height = size;
    out.displacement.values.assign(texels, 32768U);

    for (std::size_t at = 0; at < texels; ++at) {
        out.albedo.pixels[(at * 4U) + 0] = 199;
        out.albedo.pixels[(at * 4U) + 1] = 158;
        out.albedo.pixels[(at * 4U) + 2] = 138;
        out.albedo.pixels[(at * 4U) + 3] = 255;

        out.normal.pixels[(at * 4U) + 0] = 128;
        out.normal.pixels[(at * 4U) + 1] = 128;
        out.normal.pixels[(at * 4U) + 2] = 255;
        out.normal.pixels[(at * 4U) + 3] = 255;

        out.roughness.pixels[(at * 4U) + 0] = 140;
        out.roughness.pixels[(at * 4U) + 1] = 140;
        out.roughness.pixels[(at * 4U) + 2] = 140;
        out.roughness.pixels[(at * 4U) + 3] = 255;
    }

    const double cast_m = options.cast_mm * 0.001;
    const bool have_albedo = has_rgba_pixels(albedo_src);
    const bool have_spec = has_rgba_pixels(maps.specular);
    const bool scan_has_uvs = detail_scan.uvs.size() == detail_scan.positions.size();
    std::vector<std::uint8_t> covered(texels, 0);

    bake::for_each(pool, size, [&](std::size_t row) {
        for (std::size_t x = 0; x < size; ++x) {
            const std::size_t at = (row * size) + x;
            if (owner[at] < 0) {
                continue;
            }
            covered[at] = 1;
            const auto tri = static_cast<std::size_t>(owner[at]);
            const auto w0 = static_cast<double>(bary[at][0]);
            const auto w1 = static_cast<double>(bary[at][1]);
            const auto w2 = static_cast<double>(bary[at][2]);

            const std::uint32_t i0 = skin.indices[(tri * 3U) + 0];
            const std::uint32_t i1 = skin.indices[(tri * 3U) + 1];
            const std::uint32_t i2 = skin.indices[(tri * 3U) + 2];

            const Vec3d pos =
                (to_d(base_pos[i0]) * w0) + (to_d(base_pos[i1]) * w1) + (to_d(base_pos[i2]) * w2);
            const Vec3d nrm = normalize3((to_d(base_nrm[i0]) * w0) + (to_d(base_nrm[i1]) * w1) +
                                         (to_d(base_nrm[i2]) * w2));
            const auto& t0 = base_tangents[(tri * 3U) + 0];
            const auto& t1 = base_tangents[(tri * 3U) + 1];
            const auto& t2 = base_tangents[(tri * 3U) + 2];
            Vec3d tan{
                (static_cast<double>(t0[0]) * w0) + (static_cast<double>(t1[0]) * w1) +
                    (static_cast<double>(t2[0]) * w2),
                (static_cast<double>(t0[1]) * w0) + (static_cast<double>(t1[1]) * w1) +
                    (static_cast<double>(t2[1]) * w2),
                (static_cast<double>(t0[2]) * w0) + (static_cast<double>(t1[2]) * w1) +
                    (static_cast<double>(t2[2]) * w2),
            };
            tan = normalize3(tan - (nrm * dot3(nrm, tan)));
            const double t_sign = t0[3] < 0.0F ? -1.0 : 1.0;
            const Vec3d bitan = normalize3(cross3(nrm, tan) * t_sign);

            const auto eval_hit_normal = [&](const SurfaceHit& h) -> Vec3d {
                const std::size_t sb = static_cast<std::size_t>(h.triangle) * 3U;
                const std::uint32_t s0 = detail_scan.indices[sb + 0];
                const std::uint32_t s1 = detail_scan.indices[sb + 1];
                const std::uint32_t s2 = detail_scan.indices[sb + 2];
                const auto sw0 = static_cast<double>(h.barycentric.x);
                const auto sw1 = static_cast<double>(h.barycentric.y);
                const auto sw2 = static_cast<double>(h.barycentric.z);
                Vec3d sn = normalize3((to_d(detail_scan.normals[s0]) * sw0) +
                                      (to_d(detail_scan.normals[s1]) * sw1) +
                                      (to_d(detail_scan.normals[s2]) * sw2));
                if (use_scan_normal_map) {
                    const double su = (static_cast<double>(detail_scan.uvs[s0].x) * sw0) +
                                      (static_cast<double>(detail_scan.uvs[s1].x) * sw1) +
                                      (static_cast<double>(detail_scan.uvs[s2].x) * sw2);
                    const double sv = (static_cast<double>(detail_scan.uvs[s0].y) * sw0) +
                                      (static_cast<double>(detail_scan.uvs[s1].y) * sw1) +
                                      (static_cast<double>(detail_scan.uvs[s2].y) * sw2);
                    const auto nrgba = sample_rgba_bilinear(maps.normal, su, sv);
                    const double nx = (nrgba[0] * 2.0) - 1.0;
                    const double ny = (nrgba[1] * 2.0) - 1.0;
                    const double nz = (nrgba[2] * 2.0) - 1.0;
                    const auto& st0 = scan_tangents[sb + 0];
                    const auto& st1 = scan_tangents[sb + 1];
                    const auto& st2 = scan_tangents[sb + 2];
                    Vec3d st{
                        (static_cast<double>(st0[0]) * sw0) + (static_cast<double>(st1[0]) * sw1) +
                            (static_cast<double>(st2[0]) * sw2),
                        (static_cast<double>(st0[1]) * sw0) + (static_cast<double>(st1[1]) * sw1) +
                            (static_cast<double>(st2[1]) * sw2),
                        (static_cast<double>(st0[2]) * sw0) + (static_cast<double>(st1[2]) * sw1) +
                            (static_cast<double>(st2[2]) * sw2),
                    };
                    st = normalize3(st - (sn * dot3(sn, st)));
                    const Vec3d sbv = normalize3(cross3(sn, st) * (st0[3] < 0.0F ? -1.0 : 1.0));
                    sn = normalize3((st * nx) + (sbv * ny) + (sn * nz));
                }
                return sn;
            };

            const auto hit_fwd = scan_tree.ray(to_r(pos), to_r(nrm), cast_m);
            const auto hit_bwd = scan_tree.ray(to_r(pos), to_r(nrm * -1.0), cast_m);
            const bool fwd_front = hit_fwd && dot3(eval_hit_normal(*hit_fwd), nrm) > 0.0;
            const bool bwd_front = hit_bwd && dot3(eval_hit_normal(*hit_bwd), nrm) > 0.0;
            std::optional<SurfaceHit> chosen;
            double signed_dist = 0.0;
            const auto pick_pair = [&](bool use_fwd, bool use_bwd) {
                if (use_fwd && use_bwd) {
                    if (hit_fwd->distance <= hit_bwd->distance) {
                        chosen = hit_fwd;
                        signed_dist = hit_fwd->distance;
                    } else {
                        chosen = hit_bwd;
                        signed_dist = -hit_bwd->distance;
                    }
                } else if (use_fwd) {
                    chosen = hit_fwd;
                    signed_dist = hit_fwd->distance;
                } else if (use_bwd) {
                    chosen = hit_bwd;
                    signed_dist = -hit_bwd->distance;
                }
            };
            if (fwd_front || bwd_front) {
                pick_pair(fwd_front, bwd_front);
            } else if (hit_fwd || hit_bwd) {
                pick_pair(hit_fwd.has_value(), hit_bwd.has_value());
            } else if (const auto near = scan_tree.closest(to_r(pos), cast_m); near) {
                chosen = near;
                signed_dist = dot3(to_d(near->point) - pos, nrm);
            }

            if (chosen) {
                const Vec3d hn = eval_hit_normal(*chosen);
                const double tnx = dot3(hn, tan);
                const double tny = dot3(hn, bitan);
                const double tnz = dot3(hn, nrm);
                out.normal.pixels[(at * 4U) + 0] = to_unorm8((tnx * 0.5) + 0.5);
                out.normal.pixels[(at * 4U) + 1] = to_unorm8((tny * 0.5) + 0.5);
                out.normal.pixels[(at * 4U) + 2] = to_unorm8((tnz * 0.5) + 0.5);
                out.normal.pixels[(at * 4U) + 3] = 255;

                const double norm_d = 0.5 + (signed_dist / (2.0 * cast_m));
                out.displacement.values[at] = to_unorm16(norm_d);
            }

            const auto color_hit = chosen ? chosen : scan_tree.closest(to_r(pos));
            if (color_hit && scan_has_uvs) {
                const std::size_t sb = static_cast<std::size_t>(color_hit->triangle) * 3U;
                const std::uint32_t s0 = detail_scan.indices[sb + 0];
                const std::uint32_t s1 = detail_scan.indices[sb + 1];
                const std::uint32_t s2 = detail_scan.indices[sb + 2];
                const auto sw0 = static_cast<double>(color_hit->barycentric.x);
                const auto sw1 = static_cast<double>(color_hit->barycentric.y);
                const auto sw2 = static_cast<double>(color_hit->barycentric.z);
                const double su = (static_cast<double>(detail_scan.uvs[s0].x) * sw0) +
                                  (static_cast<double>(detail_scan.uvs[s1].x) * sw1) +
                                  (static_cast<double>(detail_scan.uvs[s2].x) * sw2);
                const double sv = (static_cast<double>(detail_scan.uvs[s0].y) * sw0) +
                                  (static_cast<double>(detail_scan.uvs[s1].y) * sw1) +
                                  (static_cast<double>(detail_scan.uvs[s2].y) * sw2);

                if (have_albedo) {
                    const auto c = sample_rgba_bilinear(albedo_src, su, sv);
                    out.albedo.pixels[(at * 4U) + 0] = to_unorm8(c[0]);
                    out.albedo.pixels[(at * 4U) + 1] = to_unorm8(c[1]);
                    out.albedo.pixels[(at * 4U) + 2] = to_unorm8(c[2]);
                    out.albedo.pixels[(at * 4U) + 3] = 255;
                }
                if (have_spec) {
                    const auto sp = sample_rgba_bilinear(maps.specular, su, sv);
                    const double spec_val = (0.2126 * sp[0]) + (0.7152 * sp[1]) + (0.0722 * sp[2]);
                    const double rough = std::clamp(0.62 - (0.3 * spec_val), 0.05, 1.0);
                    const std::uint8_t r8 = to_unorm8(rough);
                    out.roughness.pixels[(at * 4U) + 0] = r8;
                    out.roughness.pixels[(at * 4U) + 1] = r8;
                    out.roughness.pixels[(at * 4U) + 2] = r8;
                    out.roughness.pixels[(at * 4U) + 3] = 255;
                }
            }
        }
    });

    dilate_rgba(out.albedo, covered, 8);
    dilate_rgba(out.normal, covered, 8);
    dilate_rgba(out.roughness, covered, 8);
    dilate_gray16(out.displacement, covered, 8);

    return out;
}

}
