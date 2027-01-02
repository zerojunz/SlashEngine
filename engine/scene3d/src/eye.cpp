#include "slash/scene3d/eye.hpp"

#include "slash/core/linear.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>

namespace slash::scene3d {
namespace {

double smoothstep_d(double e0, double e1, double x) {
    const double t = std::clamp((x - e0) / std::max(e1 - e0, 1e-9), 0.0, 1.0);
    return t * t * (3.0 - (2.0 * t));
}

void compute_smooth_normals_and_tangents(std::vector<render::Vertex3D>& verts,
                                         const std::vector<std::uint32_t>& indices) {
    std::vector<std::array<double, 3>> nrm(verts.size(), {0.0, 0.0, 0.0});
    for (std::size_t t = 0; t + 2U < indices.size(); t += 3U) {
        const std::uint32_t i0 = indices[t];
        const std::uint32_t i1 = indices[t + 1U];
        const std::uint32_t i2 = indices[t + 2U];
        const auto& p0 = verts[i0].position;
        const auto& p1 = verts[i1].position;
        const auto& p2 = verts[i2].position;
        const double e1x = static_cast<double>(p1[0]) - static_cast<double>(p0[0]);
        const double e1y = static_cast<double>(p1[1]) - static_cast<double>(p0[1]);
        const double e1z = static_cast<double>(p1[2]) - static_cast<double>(p0[2]);
        const double e2x = static_cast<double>(p2[0]) - static_cast<double>(p0[0]);
        const double e2y = static_cast<double>(p2[1]) - static_cast<double>(p0[1]);
        const double e2z = static_cast<double>(p2[2]) - static_cast<double>(p0[2]);
        const double cx = (e2y * e1z) - (e2z * e1y);
        const double cy = (e2z * e1x) - (e2x * e1z);
        const double cz = (e2x * e1y) - (e2y * e1x);
        for (const std::uint32_t vi : {i0, i1, i2}) {
            nrm[vi][0] += cx;
            nrm[vi][1] += cy;
            nrm[vi][2] += cz;
        }
    }
    for (std::size_t i = 0; i < verts.size(); ++i) {
        const double len =
            std::sqrt((nrm[i][0] * nrm[i][0]) + (nrm[i][1] * nrm[i][1]) + (nrm[i][2] * nrm[i][2]));
        double nx = 0.0;
        double ny = 0.0;
        double nz = 1.0;
        if (len > 1e-12) {
            nx = nrm[i][0] / len;
            ny = nrm[i][1] / len;
            nz = nrm[i][2] / len;
        }
        verts[i].normal = {static_cast<float>(nx), static_cast<float>(ny), static_cast<float>(nz)};
        double tx = 1.0 - (nx * nx);
        double ty = -nx * ny;
        double tz = -nx * nz;
        const double tlen = std::sqrt((tx * tx) + (ty * ty) + (tz * tz));
        if (tlen > 1e-6) {
            tx /= tlen;
            ty /= tlen;
            tz /= tlen;
        } else {
            tx = 0.0;
            ty = 1.0;
            tz = 0.0;
        }
        verts[i].tangent = {static_cast<float>(tx), static_cast<float>(ty), static_cast<float>(tz),
                            1.0F};
    }
}

render::Vertex3D make_eye_vertex(double x_mm, double y_mm, double z_mm, double u, double v) {
    render::Vertex3D out{};
    out.position = {static_cast<float>(x_mm * 0.001), static_cast<float>(y_mm * 0.001),
                    static_cast<float>(z_mm * 0.001)};
    out.normal = {0.0F, 0.0F, 1.0F};
    out.uv = {static_cast<float>(u), static_cast<float>(v)};
    out.tangent = {1.0F, 0.0F, 0.0F, 1.0F};
    out.rgba = {255U, 255U, 255U, 255U};
    return out;
}

}

EyeParts build_eye(const EyeShape& shape) {
    EyeParts out;
    const double R = std::max(shape.radius_mm, 2.0);
    const double r_iris = std::clamp(shape.iris_radius_mm, 0.5, R * 0.85);
    const double R_c = std::max(shape.cornea_radius_mm, r_iris + 0.25);
    const double limbus = std::max(shape.limbus_mm, 0.05);
    const int rings = std::max(shape.rings, 8);
    const int segs = std::max(shape.segments, 8);

    const double z_join = std::sqrt(std::max((R * R) - (r_iris * r_iris), 0.0));
    const double z_c = z_join - std::sqrt(std::max((R_c * R_c) - (r_iris * r_iris), 0.0));
    const double z_apex = z_c + R_c;
    const double theta_iris =
        static_cast<double>(slash::atan2(static_cast<float>(r_iris), static_cast<float>(z_join)));
    const double limbus_rad = limbus / R;
    const double th_lo = std::max(0.0, theta_iris - (0.5 * limbus_rad));
    const double th_hi = theta_iris + (0.5 * limbus_rad);

    constexpr double kPi = std::numbers::pi;
    std::vector<double> cos_phi(static_cast<std::size_t>(segs));
    std::vector<double> sin_phi(static_cast<std::size_t>(segs));
    for (int j = 0; j < segs; ++j) {
        const auto phi =
            static_cast<float>((2.0 * kPi * static_cast<double>(j)) / static_cast<double>(segs));
        const Vec2f cs = slash::cos_sin(phi);
        cos_phi[static_cast<std::size_t>(j)] = static_cast<double>(cs.x);
        sin_phi[static_cast<std::size_t>(j)] = static_cast<double>(cs.y);
    }

    out.shell.reserve(2U + (static_cast<std::size_t>(rings - 1) * static_cast<std::size_t>(segs)));
    out.shell.push_back(make_eye_vertex(0.0, 0.0, z_apex, 0.5, 0.5));

    for (int i = 1; i < rings; ++i) {
        const auto theta =
            static_cast<float>((kPi * static_cast<double>(i)) / static_cast<double>(rings));
        const Vec2f cs_th = slash::cos_sin(theta);
        const double c_th = static_cast<double>(cs_th.x);
        const double s_th = static_cast<double>(cs_th.y);

        double rad = R;
        const double w = 1.0 - smoothstep_d(th_lo, th_hi, static_cast<double>(theta));
        if (w > 0.0) {
            const double b = z_c * c_th;
            const double disc = (b * b) - ((z_c * z_c) - (R_c * R_c));
            if (disc >= 0.0) {
                const double r_cornea = b + std::sqrt(disc);
                if (r_cornea > R) {
                    rad = R + (w * (r_cornea - R));
                }
            }
        }
        const double rho = rad * s_th;
        const double z = rad * c_th;
        const double r_uv =
            c_th >= 0.0 ? std::min(0.25, 0.25 * (rho / R)) : (0.25 + (0.25 * (1.0 - s_th)));
        for (int j = 0; j < segs; ++j) {
            const double cp = cos_phi[static_cast<std::size_t>(j)];
            const double sp = sin_phi[static_cast<std::size_t>(j)];
            const double x = rho * cp;
            const double y = rho * sp;
            const double u = 0.5 + (r_uv * cp);
            const double v = 0.5 + (r_uv * sp);
            out.shell.push_back(make_eye_vertex(x, y, z, u, v));
        }
    }
    const auto back_pole = static_cast<std::uint32_t>(out.shell.size());
    out.shell.push_back(make_eye_vertex(0.0, 0.0, -R, 0.5, 0.0));

    for (int j = 0; j < segs; ++j) {
        const auto a = static_cast<std::uint32_t>(1 + j);
        const auto b = static_cast<std::uint32_t>(1 + ((j + 1) % segs));
        out.shell_indices.push_back(0U);
        out.shell_indices.push_back(b);
        out.shell_indices.push_back(a);
    }
    for (int i = 1; i + 1 < rings; ++i) {
        const auto row0 = static_cast<std::uint32_t>(1 + ((i - 1) * segs));
        const auto row1 = static_cast<std::uint32_t>(1 + (i * segs));
        for (int j = 0; j < segs; ++j) {
            const auto jn = static_cast<std::uint32_t>((j + 1) % segs);
            const std::uint32_t a = row0 + static_cast<std::uint32_t>(j);
            const std::uint32_t b = row0 + jn;
            const std::uint32_t c = row1 + static_cast<std::uint32_t>(j);
            const std::uint32_t d = row1 + jn;
            out.shell_indices.push_back(a);
            out.shell_indices.push_back(d);
            out.shell_indices.push_back(c);
            out.shell_indices.push_back(a);
            out.shell_indices.push_back(b);
            out.shell_indices.push_back(d);
        }
    }
    const auto last_row = static_cast<std::uint32_t>(1 + ((rings - 2) * segs));
    for (int j = 0; j < segs; ++j) {
        const auto a = last_row + static_cast<std::uint32_t>(j);
        const auto b = last_row + static_cast<std::uint32_t>((j + 1) % segs);
        out.shell_indices.push_back(a);
        out.shell_indices.push_back(b);
        out.shell_indices.push_back(back_pole);
    }
    compute_smooth_normals_and_tangents(out.shell, out.shell_indices);
    out.shell[0].normal = {0.0F, 0.0F, 1.0F};
    out.shell[back_pole].normal = {0.0F, 0.0F, -1.0F};

    const double r_iris_outer = std::max(0.5, r_iris - 0.25);
    const double margin = 0.30;
    const double r_s_safe = std::max(R - margin, r_iris_outer + 0.05);
    const double r_c_safe = std::max(R_c - margin, r_iris_outer + 0.05);
    const double z_max_sclera =
        std::sqrt(std::max((r_s_safe * r_s_safe) - (r_iris_outer * r_iris_outer), 0.0));
    const double z_max_cornea =
        z_c + std::sqrt(std::max((r_c_safe * r_c_safe) - (r_iris_outer * r_iris_outer), 0.0));
    const double z_target_rim = z_apex - shape.iris_depth_mm - 0.3;
    const double z_rim = std::min({z_target_rim, z_max_sclera, z_max_cornea});
    const double z_center = std::min(z_rim + 0.3, z_apex - margin);

    constexpr int kIrisRings = 12;
    out.iris.reserve(1U + (static_cast<std::size_t>(kIrisRings) * static_cast<std::size_t>(segs)));
    out.iris.push_back(make_eye_vertex(0.0, 0.0, z_center, 0.75, 0.5));
    for (int i = 1; i <= kIrisRings; ++i) {
        const double frac = static_cast<double>(i) / static_cast<double>(kIrisRings);
        const double rho = r_iris_outer * frac;
        const double z = z_center + ((z_rim - z_center) * frac);
        const double norm_r = rho / r_iris;
        for (int j = 0; j < segs; ++j) {
            const double cp = cos_phi[static_cast<std::size_t>(j)];
            const double sp = sin_phi[static_cast<std::size_t>(j)];
            const double x = rho * cp;
            const double y = rho * sp;
            const double u = 0.75 + (0.24 * norm_r * cp);
            const double v = 0.5 + (0.48 * norm_r * sp);
            out.iris.push_back(make_eye_vertex(x, y, z, u, v));
        }
    }
    for (int j = 0; j < segs; ++j) {
        const auto a = static_cast<std::uint32_t>(1 + j);
        const auto b = static_cast<std::uint32_t>(1 + ((j + 1) % segs));
        out.iris_indices.push_back(0U);
        out.iris_indices.push_back(b);
        out.iris_indices.push_back(a);
    }
    for (int i = 1; i < kIrisRings; ++i) {
        const auto row0 = static_cast<std::uint32_t>(1 + ((i - 1) * segs));
        const auto row1 = static_cast<std::uint32_t>(1 + (i * segs));
        for (int j = 0; j < segs; ++j) {
            const auto jn = static_cast<std::uint32_t>((j + 1) % segs);
            const std::uint32_t a = row0 + static_cast<std::uint32_t>(j);
            const std::uint32_t b = row0 + jn;
            const std::uint32_t c = row1 + static_cast<std::uint32_t>(j);
            const std::uint32_t d = row1 + jn;
            out.iris_indices.push_back(a);
            out.iris_indices.push_back(d);
            out.iris_indices.push_back(c);
            out.iris_indices.push_back(a);
            out.iris_indices.push_back(b);
            out.iris_indices.push_back(d);
        }
    }
    compute_smooth_normals_and_tangents(out.iris, out.iris_indices);
    out.iris[0].normal = {0.0F, 0.0F, 1.0F};
    return out;
}

EyeSphereFit fit_eye_sphere(std::span<const Vec3> points) {
    EyeSphereFit out;
    if (points.size() < 4U) {
        if (!points.empty()) {
            double sx = 0.0;
            double sy = 0.0;
            double sz = 0.0;
            for (const Vec3& p : points) {
                sx += static_cast<double>(p.x);
                sy += static_cast<double>(p.y);
                sz += static_cast<double>(p.z);
            }
            const double inv = 1.0 / static_cast<double>(points.size());
            out.center = {static_cast<real_t>(sx * inv), static_cast<real_t>(sy * inv),
                          static_cast<real_t>(sz * inv)};
        }
        return out;
    }

    DenseMatrix ata;
    ata.rows = 4;
    ata.cols = 4;
    ata.values.assign(16U, 0.0);
    std::vector<double> atb(4U, 0.0);

    for (const Vec3& p : points) {
        const double x = static_cast<double>(p.x);
        const double y = static_cast<double>(p.y);
        const double z = static_cast<double>(p.z);
        const std::array<double, 4> row{2.0 * x, 2.0 * y, 2.0 * z, 1.0};
        const double rhs = (x * x) + (y * y) + (z * z);
        for (std::size_t r = 0; r < 4U; ++r) {
            atb[r] += row[r] * rhs;
            for (std::size_t c = 0; c < 4U; ++c) {
                ata.values[(r * 4U) + c] += row[r] * row[c];
            }
        }
    }
    for (std::size_t d = 0; d < 4U; ++d) {
        ata.values[(d * 4U) + d] += 1e-12;
    }
    const auto solved = solve_spd(std::move(ata), atb);
    if (!solved || solved.value().size() != 4U) {
        return out;
    }
    const double cx = solved.value()[0];
    const double cy = solved.value()[1];
    const double cz = solved.value()[2];
    const double r2 = (cx * cx) + (cy * cy) + (cz * cz) + solved.value()[3];
    out.center = {static_cast<real_t>(cx), static_cast<real_t>(cy), static_cast<real_t>(cz)};
    if (r2 > 1e-8) {
        out.radius = static_cast<real_t>(std::sqrt(r2));
    }
    return out;
}

}
