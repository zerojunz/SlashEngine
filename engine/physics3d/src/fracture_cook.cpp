#include "slash/physics3d/fracture_cook.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace slash::physics3d {
namespace {

constexpr float kGravity = 9.81F;
constexpr float kEpsilon = 1.0e-5F;

[[nodiscard]] float clamp_f(float v, float lo, float hi) noexcept {
    if (!std::isfinite(v)) {
        return lo;
    }
    return std::clamp(v, lo, hi);
}

[[nodiscard]] bool is_finite_vec3(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Vec3 sanitize_vec3(const Vec3& v) noexcept {
    return is_finite_vec3(v) ? v : Vec3{0.0F, 0.0F, 0.0F};
}

[[nodiscard]] std::uint32_t xorshift32(std::uint32_t& state) noexcept {
    std::uint32_t x = state;
    if (x == 0U) {
        x = 0x6D2B79F5U;
    }
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    state = x;
    return x;
}

[[nodiscard]] double rand_unit(std::uint32_t& state) noexcept {
    return static_cast<double>(xorshift32(state) & 0x00FFFFFFU) / 16777216.0;
}

[[nodiscard]] Vec3 sub_v(Vec3 a, Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] Vec3 cross_v(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] double dot_d(Vec3 a, Vec3 b) noexcept {
    return static_cast<double>(a.x) * static_cast<double>(b.x) +
           static_cast<double>(a.y) * static_cast<double>(b.y) +
           static_cast<double>(a.z) * static_cast<double>(b.z);
}

[[nodiscard]] double dist_sq_d(Vec3 a, Vec3 b) noexcept {
    const double dx = static_cast<double>(a.x) - static_cast<double>(b.x);
    const double dy = static_cast<double>(a.y) - static_cast<double>(b.y);
    const double dz = static_cast<double>(a.z) - static_cast<double>(b.z);
    return dx * dx + dy * dy + dz * dz;
}

[[nodiscard]] double signed_tet_volume(Vec3 a, Vec3 b, Vec3 c, Vec3 d) noexcept {
    return dot_d(sub_v(b, a), cross_v(sub_v(c, a), sub_v(d, a))) / 6.0;
}

[[nodiscard]] Vec2 project_planar_uv(Vec3 p, Vec3 normal, float scale) noexcept {
    const double ax = std::fabs(static_cast<double>(normal.x));
    const double ay = std::fabs(static_cast<double>(normal.y));
    const double az = std::fabs(static_cast<double>(normal.z));
    const real_t sc = scale;
    if (ax >= ay && ax >= az) {
        return {static_cast<float>(p.z * sc), static_cast<float>(p.y * sc)};
    }
    if (ay >= ax && ay >= az) {
        return {static_cast<float>(p.x * sc), static_cast<float>(p.z * sc)};
    }
    return {static_cast<float>(p.x * sc), static_cast<float>(p.y * sc)};
}

[[nodiscard]] bool is_mesh_watertight(const TriangleMeshInput& mesh) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> directed_edges;
    const std::size_t tri_count = mesh.indices.size() / 3U;
    for (std::size_t t = 0U; t < tri_count; ++t) {
        const std::uint32_t v[3] = {mesh.indices[3U * t], mesh.indices[3U * t + 1U],
                                    mesh.indices[3U * t + 2U]};
        if (v[0] == v[1] || v[1] == v[2] || v[2] == v[0]) {
            return false;
        }
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = v[e];
            const std::uint32_t b = v[(e + 1) % 3];
            directed_edges[{a, b}] += 1;
        }
    }
    if (directed_edges.empty()) {
        return false;
    }
    for (const auto& [edge, count] : directed_edges) {
        if (count != 1) {
            return false;
        }
        const auto rev = directed_edges.find({edge.second, edge.first});
        if (rev == directed_edges.end() || rev->second != 1) {
            return false;
        }
    }
    return true;
}

}

float evaluate_pacejka_tire(float slip, const PacejkaParams& params) noexcept {
    if (!std::isfinite(slip)) {
        return 0.0F;
    }
    const float b = clamp_f(params.stiffness_b, 0.1F, 50.0F);
    const float c = clamp_f(params.shape_c, 0.1F, 5.0F);
    const float d = clamp_f(params.peak_d, 0.0F, 5.0F);
    const float e = clamp_f(params.curvature_e, -5.0F, 1.0F);
    const float bx = b * slip;
    const float inner = bx - e * (bx - slash::atan2(bx, 1.0F));
    const float angle = c * slash::atan2(inner, 1.0F);
    return d * slash::cos_sin(angle).y;
}

std::vector<float> compute_anti_roll_forces(const std::vector<WheelContactState>& wheels,
                                            const std::vector<AntiRollBarConfig>& bars) {
    std::vector<float> delta(wheels.size(), 0.0F);
    for (const AntiRollBarConfig& bar : bars) {
        if (bar.left_wheel >= wheels.size() || bar.right_wheel >= wheels.size() ||
            bar.left_wheel == bar.right_wheel) {
            continue;
        }
        const float k =
            (std::isfinite(bar.stiffness) && bar.stiffness > 0.0F) ? bar.stiffness : 0.0F;
        const float comp_l =
            (wheels[bar.left_wheel].in_contact && std::isfinite(wheels[bar.left_wheel].compression))
                ? wheels[bar.left_wheel].compression
                : 0.0F;
        const float comp_r = (wheels[bar.right_wheel].in_contact &&
                              std::isfinite(wheels[bar.right_wheel].compression))
                                 ? wheels[bar.right_wheel].compression
                                 : 0.0F;
        const float diff = comp_l - comp_r;
        const float force = diff * k;
        if (std::isfinite(force)) {
            delta[bar.left_wheel] += force;
            delta[bar.right_wheel] -= force;
        }
    }
    return delta;
}

BuoyancyForceResult compute_hull_buoyancy(float hull_bottom_y, float hull_height,
                                          float water_surface_y, Vec3 linear_velocity,
                                          const BuoyancyHullConfig& config) noexcept {
    BuoyancyForceResult out;
    if (!std::isfinite(hull_bottom_y) || !std::isfinite(hull_height) ||
        !std::isfinite(water_surface_y) || hull_height <= kEpsilon) {
        return out;
    }
    const float depth = water_surface_y - hull_bottom_y;
    const float frac = clamp_f(depth / hull_height, 0.0F, 1.0F);
    out.submerged_fraction = frac;
    if (frac <= 0.0F) {
        return out;
    }
    const Vec3 vel = sanitize_vec3(linear_velocity);
    const float density = clamp_f(config.water_density, 0.0F, 20000.0F);
    const float vol = clamp_f(config.hull_volume_m3, 0.0F, 100000.0F);
    const float drag = clamp_f(config.linear_drag, 0.0F, 100.0F);
    const real_t drag_coeff = drag * frac * density * 0.01F;
    out.upward_force_n = {0.0F, density * vol * frac * kGravity, 0.0F};
    out.drag_force_n = {-vel.x * drag_coeff, -vel.y * drag_coeff, -vel.z * drag_coeff};
    return out;
}

Result<GeometryCollection> cook_geometry_collection(const TriangleMeshInput& mesh,
                                                    const FractureCookOptions& options) {
    if (mesh.positions.empty() || mesh.indices.size() < 3U || (mesh.indices.size() % 3U) != 0U) {
        return make_error(ErrorCode::InvalidArgument,
                          "fracture cooker requires a non-empty indexed triangle mesh");
    }
    for (const std::uint32_t idx : mesh.indices) {
        if (idx >= mesh.positions.size()) {
            return make_error(ErrorCode::InvalidArgument,
                              "triangle mesh index out of range in fracture cooker");
        }
    }

    const bool watertight = is_mesh_watertight(mesh);
    if (!watertight && !options.allow_non_watertight) {
        return make_error(ErrorCode::InvalidArgument,
                          "mesh is not watertight and allow_non_watertight is false");
    }

    const real_t max_r = std::numeric_limits<real_t>::max();
    const real_t low_r = std::numeric_limits<real_t>::lowest();
    Vec3 bmin{max_r, max_r, max_r};
    Vec3 bmax{low_r, low_r, low_r};
    for (const Vec3& p : mesh.positions) {
        if (!is_finite_vec3(p)) {
            return make_error(ErrorCode::InvalidArgument,
                              "mesh contains non-finite vertex position");
        }
        bmin.x = std::min(bmin.x, p.x);
        bmin.y = std::min(bmin.y, p.y);
        bmin.z = std::min(bmin.z, p.z);
        bmax.x = std::max(bmax.x, p.x);
        bmax.y = std::max(bmax.y, p.y);
        bmax.z = std::max(bmax.z, p.z);
    }

    const double span_x = static_cast<double>(bmax.x) - static_cast<double>(bmin.x);
    const double span_y = static_cast<double>(bmax.y) - static_cast<double>(bmin.y);
    const double span_z = static_cast<double>(bmax.z) - static_cast<double>(bmin.z);
    if (!std::isfinite(span_x) || !std::isfinite(span_y) || !std::isfinite(span_z)) {
        return make_error(ErrorCode::InvalidArgument, "mesh bounding box span overflows");
    }

    const std::uint32_t cell_count = std::clamp<std::uint32_t>(options.cell_count, 2U, 256U);
    std::uint32_t rng = options.seed ^ 0x9E3779B9U;
    std::vector<Vec3> sites;
    sites.reserve(cell_count);
    for (std::uint32_t i = 0U; i < cell_count; ++i) {
        sites.push_back(
            {static_cast<real_t>(static_cast<double>(bmin.x) + rand_unit(rng) * span_x),
             static_cast<real_t>(static_cast<double>(bmin.y) + rand_unit(rng) * span_y),
             static_cast<real_t>(static_cast<double>(bmin.z) + rand_unit(rng) * span_z)});
    }

    std::vector<std::vector<std::size_t>> cell_tris(cell_count);
    const std::size_t tri_count = mesh.indices.size() / 3U;
    for (std::size_t t = 0U; t < tri_count; ++t) {
        const std::uint32_t i0 = mesh.indices[3U * t];
        const std::uint32_t i1 = mesh.indices[3U * t + 1U];
        const std::uint32_t i2 = mesh.indices[3U * t + 2U];
        if (i0 == i1 || i1 == i2 || i2 == i0) {
            continue;
        }
        const Vec3& v0 = mesh.positions[i0];
        const Vec3& v1 = mesh.positions[i1];
        const Vec3& v2 = mesh.positions[i2];
        const Vec3 cen{static_cast<real_t>((static_cast<double>(v0.x) + static_cast<double>(v1.x) +
                                            static_cast<double>(v2.x)) /
                                           3.0),
                       static_cast<real_t>((static_cast<double>(v0.y) + static_cast<double>(v1.y) +
                                            static_cast<double>(v2.y)) /
                                           3.0),
                       static_cast<real_t>((static_cast<double>(v0.z) + static_cast<double>(v1.z) +
                                            static_cast<double>(v2.z)) /
                                           3.0)};
        std::uint32_t best_cell = 0U;
        double best_d2 = dist_sq_d(cen, sites[0]);
        for (std::uint32_t c = 1U; c < cell_count; ++c) {
            const double d2 = dist_sq_d(cen, sites[c]);
            if (d2 < best_d2) {
                best_d2 = d2;
                best_cell = c;
            }
        }
        cell_tris[best_cell].push_back(t);
    }

    GeometryCollection collection;
    collection.seed = options.seed;
    collection.source_watertight = watertight;
    const float uv_scale =
        (std::isfinite(options.interior_uv_scale) && options.interior_uv_scale > 0.0F)
            ? options.interior_uv_scale
            : 1.0F;
    const float min_vol =
        (std::isfinite(options.min_piece_volume) && options.min_piece_volume > 0.0F)
            ? options.min_piece_volume
            : 1.0e-4F;

    std::map<std::pair<std::uint32_t, std::uint32_t>, std::vector<std::uint32_t>> edge_owners;
    std::set<std::pair<std::uint32_t, std::uint32_t>> bonds;

    for (std::uint32_t c = 0U; c < cell_count; ++c) {
        if (cell_tris[c].empty()) {
            continue;
        }
        FractureShard shard;
        shard.shard_id = static_cast<std::uint32_t>(collection.shards.size()) + 1U;
        shard.exterior_material = mesh.exterior_material;
        shard.interior_material = options.interior_material;
        shard.bounds_min = {max_r, max_r, max_r};
        shard.bounds_max = {low_r, low_r, low_r};

        double sum_x = 0.0;
        double sum_y = 0.0;
        double sum_z = 0.0;
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> local_directed_edges;

        for (const std::size_t t : cell_tris[c]) {
            const auto base_v = static_cast<std::uint32_t>(shard.positions.size());
            const std::uint32_t src_i[3] = {mesh.indices[3U * t], mesh.indices[3U * t + 1U],
                                            mesh.indices[3U * t + 2U]};
            for (int k = 0; k < 3; ++k) {
                const Vec3 p = mesh.positions[src_i[k]];
                shard.positions.push_back(p);
                shard.uvs.push_back(src_i[k] < mesh.uvs.size() ? mesh.uvs[src_i[k]] : Vec2{});
                shard.bounds_min.x = std::min(shard.bounds_min.x, p.x);
                shard.bounds_min.y = std::min(shard.bounds_min.y, p.y);
                shard.bounds_min.z = std::min(shard.bounds_min.z, p.z);
                shard.bounds_max.x = std::max(shard.bounds_max.x, p.x);
                shard.bounds_max.y = std::max(shard.bounds_max.y, p.y);
                shard.bounds_max.z = std::max(shard.bounds_max.z, p.z);
                sum_x += static_cast<double>(p.x);
                sum_y += static_cast<double>(p.y);
                sum_z += static_cast<double>(p.z);
            }
            shard.indices.push_back(base_v);
            shard.indices.push_back(base_v + 1U);
            shard.indices.push_back(base_v + 2U);
            shard.interior_face_flags.push_back(false);

            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = src_i[e];
                const std::uint32_t b = src_i[(e + 1) % 3];
                local_directed_edges[{a, b}] += 1;
                const auto ukey = a < b ? std::pair{a, b} : std::pair{b, a};
                std::vector<std::uint32_t>& owners = edge_owners[ukey];
                bool seen = false;
                for (const std::uint32_t other : owners) {
                    if (other == shard.shard_id) {
                        seen = true;
                        continue;
                    }
                    const auto bpair = other < shard.shard_id ? std::pair{other, shard.shard_id}
                                                              : std::pair{shard.shard_id, other};
                    bonds.insert(bpair);
                }
                if (!seen) {
                    owners.push_back(shard.shard_id);
                }
            }
        }

        const double inv_n = 1.0 / static_cast<double>(shard.positions.size());
        shard.center_of_mass = {static_cast<real_t>(sum_x * inv_n),
                                static_cast<real_t>(sum_y * inv_n),
                                static_cast<real_t>(sum_z * inv_n)};

        const auto center_idx = static_cast<std::uint32_t>(shard.positions.size());
        shard.positions.push_back(shard.center_of_mass);
        shard.uvs.push_back({0.5F, 0.5F});

        for (const auto& [edge, count] : local_directed_edges) {
            if (count != 1) {
                continue;
            }
            if (local_directed_edges.contains({edge.second, edge.first})) {
                continue;
            }
            const Vec3 p0 = mesh.positions[edge.second];
            const Vec3 p1 = mesh.positions[edge.first];
            const Vec3 n = cross_v(sub_v(p1, p0), sub_v(shard.center_of_mass, p0));
            const double area2 = dot_d(n, n);
            if (!std::isfinite(area2) || area2 <= 1.0e-12) {
                continue;
            }
            const auto i0 = static_cast<std::uint32_t>(shard.positions.size());
            shard.positions.push_back(p0);
            shard.uvs.push_back(project_planar_uv(p0, n, uv_scale));
            shard.positions.push_back(p1);
            shard.uvs.push_back(project_planar_uv(p1, n, uv_scale));
            shard.indices.push_back(i0);
            shard.indices.push_back(i0 + 1U);
            shard.indices.push_back(center_idx);
            shard.interior_face_flags.push_back(true);
        }

        const double ex = std::max(static_cast<double>(shard.bounds_max.x) -
                                       static_cast<double>(shard.bounds_min.x),
                                   1.0e-3);
        const double ey = std::max(static_cast<double>(shard.bounds_max.y) -
                                       static_cast<double>(shard.bounds_min.y),
                                   1.0e-3);
        const double ez = std::max(static_cast<double>(shard.bounds_max.z) -
                                       static_cast<double>(shard.bounds_min.z),
                                   1.0e-3);
        shard.estimated_volume = std::max(static_cast<float>(ex * ey * ez), min_vol);
        collection.shards.push_back(std::move(shard));
    }

    collection.adjacency_bonds.assign(bonds.begin(), bonds.end());
    return collection;
}

DebrisObjectPool::DebrisObjectPool(std::size_t capacity)
    : slots_(std::max<std::size_t>(capacity, 1U)) {}

std::size_t DebrisObjectPool::spawn(std::uint32_t shard_id, Vec3 position, Vec3 velocity,
                                    float lifetime_sec) {
    const float life = (std::isfinite(lifetime_sec) && lifetime_sec > 0.0F) ? lifetime_sec : 5.0F;
    const Vec3 safe_pos = sanitize_vec3(position);
    const Vec3 safe_vel = sanitize_vec3(velocity);
    for (std::size_t i = 0U; i < slots_.size(); ++i) {
        if (!slots_[i].active) {
            slots_[i] = {.shard_id = shard_id,
                         .position = safe_pos,
                         .velocity = safe_vel,
                         .age_sec = 0.0F,
                         .lifetime_sec = life,
                         .active = true};
            return i;
        }
    }
    std::size_t victim = 0U;
    float lowest_remaining = slots_[0].lifetime_sec - slots_[0].age_sec;
    for (std::size_t i = 1U; i < slots_.size(); ++i) {
        const float rem = slots_[i].lifetime_sec - slots_[i].age_sec;
        if (rem < lowest_remaining) {
            lowest_remaining = rem;
            victim = i;
        }
    }
    recycle_cursor_ = (victim + 1U) % slots_.size();
    slots_[victim] = {.shard_id = shard_id,
                      .position = safe_pos,
                      .velocity = safe_vel,
                      .age_sec = 0.0F,
                      .lifetime_sec = life,
                      .active = true};
    return victim;
}

void DebrisObjectPool::step(float dt_seconds, Vec3 gravity) {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return;
    }
    const Vec3 g = sanitize_vec3(gravity);
    const real_t dt = dt_seconds;
    for (DebrisSlot& s : slots_) {
        if (!s.active) {
            continue;
        }
        s.age_sec += dt_seconds;
        if (s.age_sec >= s.lifetime_sec) {
            s.active = false;
            continue;
        }
        s.velocity.x += g.x * dt;
        s.velocity.y += g.y * dt;
        s.velocity.z += g.z * dt;
        s.position.x += s.velocity.x * dt;
        s.position.y += s.velocity.y * dt;
        s.position.z += s.velocity.z * dt;
    }
}

std::size_t DebrisObjectPool::active_count() const noexcept {
    std::size_t count = 0U;
    for (const DebrisSlot& s : slots_) {
        if (s.active) {
            ++count;
        }
    }
    return count;
}

Result<TetrahedralCage> build_tetrahedral_cage_from_mesh(const TriangleMeshInput& mesh,
                                                         int grid_resolution) {
    if (mesh.positions.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "tetrahedral cage requires non-empty mesh positions");
    }
    const real_t max_r = std::numeric_limits<real_t>::max();
    const real_t low_r = std::numeric_limits<real_t>::lowest();
    Vec3 bmin{max_r, max_r, max_r};
    Vec3 bmax{low_r, low_r, low_r};
    for (const Vec3& p : mesh.positions) {
        if (!is_finite_vec3(p)) {
            return make_error(ErrorCode::InvalidArgument,
                              "mesh contains non-finite vertex position");
        }
        bmin.x = std::min(bmin.x, p.x);
        bmin.y = std::min(bmin.y, p.y);
        bmin.z = std::min(bmin.z, p.z);
        bmax.x = std::max(bmax.x, p.x);
        bmax.y = std::max(bmax.y, p.y);
        bmax.z = std::max(bmax.z, p.z);
    }

    const double span_x = static_cast<double>(bmax.x) - static_cast<double>(bmin.x);
    const double span_y = static_cast<double>(bmax.y) - static_cast<double>(bmin.y);
    const double span_z = static_cast<double>(bmax.z) - static_cast<double>(bmin.z);
    if (!std::isfinite(span_x) || !std::isfinite(span_y) || !std::isfinite(span_z)) {
        return make_error(ErrorCode::InvalidArgument, "mesh bounding box span overflows");
    }

    const int res = std::clamp(grid_resolution, 1, 16);
    const int n = res + 1;
    const auto n_sz = static_cast<std::size_t>(n);
    const auto res_sz = static_cast<std::size_t>(res);
    const double res_d = static_cast<double>(res);
    const double sx = std::max(span_x, 1.0e-3) / res_d;
    const double sy = std::max(span_y, 1.0e-3) / res_d;
    const double sz = std::max(span_z, 1.0e-3) / res_d;

    TetrahedralCage cage;
    cage.vertices.reserve(n_sz * n_sz * n_sz);
    for (int iz = 0; iz <= res; ++iz) {
        for (int iy = 0; iy <= res; ++iy) {
            for (int ix = 0; ix <= res; ++ix) {
                cage.vertices.push_back({static_cast<real_t>(static_cast<double>(bmin.x) +
                                                             static_cast<double>(ix) * sx),
                                         static_cast<real_t>(static_cast<double>(bmin.y) +
                                                             static_cast<double>(iy) * sy),
                                         static_cast<real_t>(static_cast<double>(bmin.z) +
                                                             static_cast<double>(iz) * sz)});
            }
        }
    }

    const auto vidx = [n](int x, int y, int z) noexcept -> std::uint32_t {
        return static_cast<std::uint32_t>((z * n + y) * n + x);
    };

    cage.tetrahedra.reserve(res_sz * res_sz * res_sz * 5U);
    double total_vol = 0.0;
    for (int iz = 0; iz < res; ++iz) {
        for (int iy = 0; iy < res; ++iy) {
            for (int ix = 0; ix < res; ++ix) {
                const std::uint32_t v000 = vidx(ix, iy, iz);
                const std::uint32_t v100 = vidx(ix + 1, iy, iz);
                const std::uint32_t v010 = vidx(ix, iy + 1, iz);
                const std::uint32_t v110 = vidx(ix + 1, iy + 1, iz);
                const std::uint32_t v001 = vidx(ix, iy, iz + 1);
                const std::uint32_t v101 = vidx(ix + 1, iy, iz + 1);
                const std::uint32_t v011 = vidx(ix, iy + 1, iz + 1);
                const std::uint32_t v111 = vidx(ix + 1, iy + 1, iz + 1);

                const bool odd = ((ix + iy + iz) & 1) != 0;
                const std::array<std::array<std::uint32_t, 4>, 5> tets =
                    odd ? std::array<std::array<std::uint32_t, 4>, 5>{{
                              {v000, v100, v010, v001},
                              {v110, v010, v100, v111},
                              {v101, v100, v001, v111},
                              {v011, v001, v010, v111},
                              {v100, v010, v001, v111},
                          }}
                        : std::array<std::array<std::uint32_t, 4>, 5>{{
                              {v000, v100, v110, v101},
                              {v000, v110, v010, v011},
                              {v000, v001, v101, v011},
                              {v111, v110, v101, v011},
                              {v000, v101, v110, v011},
                          }};
                for (const auto& t : tets) {
                    cage.tetrahedra.push_back(t);
                    total_vol += signed_tet_volume(cage.vertices[t[0]], cage.vertices[t[1]],
                                                   cage.vertices[t[2]], cage.vertices[t[3]]);
                }
            }
        }
    }

    cage.surface_to_cage.reserve(mesh.positions.size());
    for (const Vec3& p : mesh.positions) {
        const double rx =
            std::clamp((static_cast<double>(p.x) - static_cast<double>(bmin.x)) / sx, 0.0, res_d);
        const double ry =
            std::clamp((static_cast<double>(p.y) - static_cast<double>(bmin.y)) / sy, 0.0, res_d);
        const double rz =
            std::clamp((static_cast<double>(p.z) - static_cast<double>(bmin.z)) / sz, 0.0, res_d);
        const int ix = std::clamp(static_cast<int>(std::lround(rx)), 0, res);
        const int iy = std::clamp(static_cast<int>(std::lround(ry)), 0, res);
        const int iz = std::clamp(static_cast<int>(std::lround(rz)), 0, res);
        cage.surface_to_cage.push_back(vidx(ix, iy, iz));
    }

    cage.total_volume = static_cast<float>(total_vol);
    return cage;
}

}
