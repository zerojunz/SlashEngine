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

[[nodiscard]] std::uint32_t xorshift32(std::uint32_t& state) noexcept {
    if (state == 0U) {
        state = 0x6D2B79F5U;
    }
    std::uint32_t x = state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    state = x;
    return x;
}

[[nodiscard]] float rand_unit(std::uint32_t& state) noexcept {
    return static_cast<float>(xorshift32(state) & 0x00FFFFFFU) / 16777216.0F;
}

[[nodiscard]] Vec3 sub_v(Vec3 a, Vec3 b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

[[nodiscard]] Vec3 cross_v(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] float dot_v(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] float dist_sq_v(Vec3 a, Vec3 b) noexcept {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

[[nodiscard]] float signed_tet_volume(Vec3 a, Vec3 b, Vec3 c, Vec3 d) noexcept {
    return dot_v(sub_v(b, a), cross_v(sub_v(c, a), sub_v(d, a))) / 6.0F;
}

[[nodiscard]] Vec2 project_planar_uv(Vec3 p, Vec3 normal, float scale) noexcept {
    const float ax = std::fabs(normal.x);
    const float ay = std::fabs(normal.y);
    const float az = std::fabs(normal.z);
    if (ax >= ay && ax >= az) {
        return {p.z * scale, p.y * scale};
    }
    if (ay >= ax && ay >= az) {
        return {p.x * scale, p.z * scale};
    }
    return {p.x * scale, p.y * scale};
}

[[nodiscard]] bool is_mesh_watertight(const TriangleMeshInput& mesh) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, int> edge_counts;
    const std::size_t tri_count = mesh.indices.size() / 3U;
    for (std::size_t t = 0U; t < tri_count; ++t) {
        const std::uint32_t v[3] = {mesh.indices[3U * t], mesh.indices[3U * t + 1U],
                                    mesh.indices[3U * t + 2U]};
        for (int e = 0; e < 3; ++e) {
            const std::uint32_t a = v[e];
            const std::uint32_t b = v[(e + 1) % 3];
            const auto key = a < b ? std::pair{a, b} : std::pair{b, a};
            edge_counts[key] += 1;
        }
    }
    if (edge_counts.empty()) {
        return false;
    }
    for (const auto& [edge, count] : edge_counts) {
        (void)edge;
        if (count != 2) {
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
            wheels[bar.left_wheel].in_contact ? wheels[bar.left_wheel].compression : 0.0F;
        const float comp_r =
            wheels[bar.right_wheel].in_contact ? wheels[bar.right_wheel].compression : 0.0F;
        const float diff = comp_l - comp_r;
        const float force = diff * k;
        delta[bar.left_wheel] += force;
        delta[bar.right_wheel] -= force;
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
    const float density = clamp_f(config.water_density, 0.0F, 20000.0F);
    const float vol = clamp_f(config.hull_volume_m3, 0.0F, 100000.0F);
    const float drag = clamp_f(config.linear_drag, 0.0F, 100.0F);
    out.upward_force_n = {0.0F, density * vol * frac * kGravity, 0.0F};
    out.drag_force_n = {-linear_velocity.x * drag * frac * density * 0.01F,
                        -linear_velocity.y * drag * frac * density * 0.01F,
                        -linear_velocity.z * drag * frac * density * 0.01F};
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

    Vec3 bmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
              std::numeric_limits<float>::max()};
    Vec3 bmax{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
              std::numeric_limits<float>::lowest()};
    for (const Vec3& p : mesh.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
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

    const std::uint32_t cell_count = std::clamp<std::uint32_t>(options.cell_count, 2U, 256U);
    std::uint32_t rng = options.seed;
    std::vector<Vec3> sites;
    sites.reserve(cell_count);
    for (std::uint32_t i = 0U; i < cell_count; ++i) {
        sites.push_back({bmin.x + rand_unit(rng) * (bmax.x - bmin.x),
                         bmin.y + rand_unit(rng) * (bmax.y - bmin.y),
                         bmin.z + rand_unit(rng) * (bmax.z - bmin.z)});
    }

    std::vector<std::vector<std::size_t>> cell_tris(cell_count);
    const std::size_t tri_count = mesh.indices.size() / 3U;
    for (std::size_t t = 0U; t < tri_count; ++t) {
        const Vec3& v0 = mesh.positions[mesh.indices[3U * t]];
        const Vec3& v1 = mesh.positions[mesh.indices[3U * t + 1U]];
        const Vec3& v2 = mesh.positions[mesh.indices[3U * t + 2U]];
        const Vec3 cen{(v0.x + v1.x + v2.x) / 3.0F, (v0.y + v1.y + v2.y) / 3.0F,
                       (v0.z + v1.z + v2.z) / 3.0F};
        std::uint32_t best_cell = 0U;
        float best_d2 = dist_sq_v(cen, sites[0]);
        for (std::uint32_t c = 1U; c < cell_count; ++c) {
            const float d2 = dist_sq_v(cen, sites[c]);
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

    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> edge_owner;
    std::set<std::pair<std::uint32_t, std::uint32_t>> bonds;

    for (std::uint32_t c = 0U; c < cell_count; ++c) {
        if (cell_tris[c].empty()) {
            continue;
        }
        FractureShard shard;
        shard.shard_id = static_cast<std::uint32_t>(collection.shards.size()) + 1U;
        shard.exterior_material = mesh.exterior_material;
        shard.interior_material = options.interior_material;
        shard.bounds_min = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()};
        shard.bounds_max = {std::numeric_limits<float>::lowest(),
                            std::numeric_limits<float>::lowest(),
                            std::numeric_limits<float>::lowest()};

        Vec3 sum{0.0F, 0.0F, 0.0F};
        std::map<std::pair<std::uint32_t, std::uint32_t>, int> local_edges;

        for (const std::size_t t : cell_tris[c]) {
            const std::uint32_t base_v = static_cast<std::uint32_t>(shard.positions.size());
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
                sum.x += p.x;
                sum.y += p.y;
                sum.z += p.z;
            }
            shard.indices.push_back(base_v);
            shard.indices.push_back(base_v + 1U);
            shard.indices.push_back(base_v + 2U);
            shard.interior_face_flags.push_back(false);

            for (int e = 0; e < 3; ++e) {
                const std::uint32_t a = src_i[e];
                const std::uint32_t b = src_i[(e + 1) % 3];
                const auto ukey = a < b ? std::pair{a, b} : std::pair{b, a};
                local_edges[ukey] += 1;
                if (const auto oit = edge_owner.find(ukey); oit != edge_owner.end()) {
                    if (oit->second != shard.shard_id) {
                        const auto bpair = oit->second < shard.shard_id
                                               ? std::pair{oit->second, shard.shard_id}
                                               : std::pair{shard.shard_id, oit->second};
                        bonds.insert(bpair);
                    }
                } else {
                    edge_owner.emplace(ukey, shard.shard_id);
                }
            }
        }

        const float inv_n = 1.0F / static_cast<float>(shard.positions.size());
        shard.center_of_mass = {sum.x * inv_n, sum.y * inv_n, sum.z * inv_n};

        const std::uint32_t center_idx = static_cast<std::uint32_t>(shard.positions.size());
        shard.positions.push_back(shard.center_of_mass);
        shard.uvs.push_back({0.5F, 0.5F});

        for (const auto& [edge, count] : local_edges) {
            if (count != 1) {
                continue;
            }
            const Vec3 p0 = mesh.positions[edge.first];
            const Vec3 p1 = mesh.positions[edge.second];
            const Vec3 n = cross_v(sub_v(p1, p0), sub_v(shard.center_of_mass, p0));
            const std::uint32_t i0 = static_cast<std::uint32_t>(shard.positions.size());
            shard.positions.push_back(p0);
            shard.uvs.push_back(project_planar_uv(p0, n, uv_scale));
            shard.positions.push_back(p1);
            shard.uvs.push_back(project_planar_uv(p1, n, uv_scale));
            shard.indices.push_back(i0);
            shard.indices.push_back(i0 + 1U);
            shard.indices.push_back(center_idx);
            shard.interior_face_flags.push_back(true);
        }

        const real_t min_extent = 1.0e-3F;
        const real_t ex = std::max(shard.bounds_max.x - shard.bounds_min.x, min_extent);
        const real_t ey = std::max(shard.bounds_max.y - shard.bounds_min.y, min_extent);
        const real_t ez = std::max(shard.bounds_max.z - shard.bounds_min.z, min_extent);
        const double vol =
            static_cast<double>(ex) * static_cast<double>(ey) * static_cast<double>(ez);
        shard.estimated_volume = std::max(static_cast<float>(vol), options.min_piece_volume);
        collection.shards.push_back(std::move(shard));
    }

    collection.adjacency_bonds.assign(bonds.begin(), bonds.end());
    return collection;
}

DebrisObjectPool::DebrisObjectPool(std::size_t capacity)
    : slots_(std::max<std::size_t>(capacity, 1U)) {}

std::size_t DebrisObjectPool::spawn(std::uint32_t shard_id, Vec3 position, Vec3 velocity,
                                    float lifetime_sec) {
    const float life = (std::isfinite(lifetime_sec) && lifetime_sec > 0.05F) ? lifetime_sec : 5.0F;
    for (std::size_t i = 0U; i < slots_.size(); ++i) {
        if (!slots_[i].active) {
            slots_[i] = {.shard_id = shard_id,
                         .position = position,
                         .velocity = velocity,
                         .age_sec = 0.0F,
                         .lifetime_sec = life,
                         .active = true};
            return i;
        }
    }
    const std::size_t idx = recycle_cursor_ % slots_.size();
    recycle_cursor_ = (recycle_cursor_ + 1U) % slots_.size();
    slots_[idx] = {.shard_id = shard_id,
                   .position = position,
                   .velocity = velocity,
                   .age_sec = 0.0F,
                   .lifetime_sec = life,
                   .active = true};
    return idx;
}

void DebrisObjectPool::step(float dt_seconds, Vec3 gravity) {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return;
    }
    for (DebrisSlot& s : slots_) {
        if (!s.active) {
            continue;
        }
        s.age_sec += dt_seconds;
        if (s.age_sec >= s.lifetime_sec) {
            s.active = false;
            continue;
        }
        s.velocity.x += gravity.x * dt_seconds;
        s.velocity.y += gravity.y * dt_seconds;
        s.velocity.z += gravity.z * dt_seconds;
        s.position.x += s.velocity.x * dt_seconds;
        s.position.y += s.velocity.y * dt_seconds;
        s.position.z += s.velocity.z * dt_seconds;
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
    Vec3 bmin{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
              std::numeric_limits<float>::max()};
    Vec3 bmax{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
              std::numeric_limits<float>::lowest()};
    for (const Vec3& p : mesh.positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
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

    const int res = std::clamp(grid_resolution, 1, 16);
    const int n = res + 1;
    const real_t min_extent = 1.0e-3F;
    const real_t res_r = static_cast<real_t>(res);
    const real_t sx = std::max(bmax.x - bmin.x, min_extent) / res_r;
    const real_t sy = std::max(bmax.y - bmin.y, min_extent) / res_r;
    const real_t sz = std::max(bmax.z - bmin.z, min_extent) / res_r;

    TetrahedralCage cage;
    cage.vertices.reserve(static_cast<std::size_t>(n * n * n));
    for (int iz = 0; iz <= res; ++iz) {
        for (int iy = 0; iy <= res; ++iy) {
            for (int ix = 0; ix <= res; ++ix) {
                cage.vertices.push_back({bmin.x + static_cast<real_t>(ix) * sx,
                                         bmin.y + static_cast<real_t>(iy) * sy,
                                         bmin.z + static_cast<real_t>(iz) * sz});
            }
        }
    }

    auto vidx = [n](int x, int y, int z) noexcept -> std::uint32_t {
        return static_cast<std::uint32_t>((z * n + y) * n + x);
    };

    cage.tetrahedra.reserve(static_cast<std::size_t>(res * res * res * 5));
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

                const std::array<std::array<std::uint32_t, 4>, 5> tets{{
                    {v000, v100, v110, v101},
                    {v000, v110, v010, v011},
                    {v000, v001, v101, v011},
                    {v111, v110, v101, v011},
                    {v000, v110, v101, v011},
                }};
                for (const auto& t : tets) {
                    cage.tetrahedra.push_back(t);
                    total_vol +=
                        std::fabs(signed_tet_volume(cage.vertices[t[0]], cage.vertices[t[1]],
                                                    cage.vertices[t[2]], cage.vertices[t[3]]));
                }
            }
        }
    }

    cage.surface_to_cage.reserve(mesh.positions.size());
    for (const Vec3& p : mesh.positions) {
        const int ix = std::clamp(static_cast<int>(std::lround((p.x - bmin.x) / sx)), 0, res);
        const int iy = std::clamp(static_cast<int>(std::lround((p.y - bmin.y) / sy)), 0, res);
        const int iz = std::clamp(static_cast<int>(std::lround((p.z - bmin.z) / sz)), 0, res);
        cage.surface_to_cage.push_back(vidx(ix, iy, iz));
    }

    cage.total_volume = static_cast<float>(total_vol);
    return cage;
}

}
