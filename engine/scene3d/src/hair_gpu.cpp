#include "slash/scene3d/hair_gpu.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace slash::scene3d {

namespace {

[[nodiscard]] float clamp01(float v) noexcept {
    if (!std::isfinite(v)) {
        return 0.0F;
    }
    return std::clamp(v, 0.0F, 1.0F);
}

[[nodiscard]] float sanitize_clamp(float v, float lo, float hi, float fallback) noexcept {
    if (!std::isfinite(v)) {
        return fallback;
    }
    return std::clamp(v, lo, hi);
}

[[nodiscard]] bool is_finite_vec(Vec3 v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Vec3 sanitize_vec(Vec3 v) noexcept {
    return is_finite_vec(v) ? v : Vec3{0.0F, 0.0F, 0.0F};
}

[[nodiscard]] Vec3 norm3(Vec3 v, Vec3 fallback) noexcept {
    if (!is_finite_vec(v)) {
        return fallback;
    }
    const double vx = v.x;
    const double vy = v.y;
    const double vz = v.z;
    const double len = std::hypot(vx, std::hypot(vy, vz));
    if (!std::isfinite(len) || len <= 1.0e-6) {
        return fallback;
    }
    return {static_cast<real_t>(vx / len), static_cast<real_t>(vy / len),
            static_cast<real_t>(vz / len)};
}

[[nodiscard]] float dot3(Vec3 a, Vec3 b) noexcept {
    const double ax = a.x;
    const double ay = a.y;
    const double az = a.z;
    const double bx = b.x;
    const double by = b.y;
    const double bz = b.z;
    return static_cast<float>(ax * bx + ay * by + az * bz);
}

[[nodiscard]] Vec3 cross3(Vec3 a, Vec3 b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

[[nodiscard]] float dist3(Vec3 a, Vec3 b) noexcept {
    const double dx = static_cast<double>(b.x) - static_cast<double>(a.x);
    const double dy = static_cast<double>(b.y) - static_cast<double>(a.y);
    const double dz = static_cast<double>(b.z) - static_cast<double>(a.z);
    const double d = std::hypot(dx, std::hypot(dy, dz));
    return std::isfinite(d) ? static_cast<float>(d) : 0.0F;
}

[[nodiscard]] float gaussian_lobe(float x, float beta) noexcept {
    const float b = sanitize_clamp(beta, 0.02F, 2.0F, 0.25F);
    const float inv_s = 1.0F / (b * b);
    return slash::exp(-std::min(0.5F * x * x * inv_s, 40.0F)) / (b * 2.5066283F);
}

}

void GpuHairGroom::add_strand(const std::vector<Vec3>& points, float root_radius,
                              float tip_radius) {
    if (points.size() < 2U) {
        return;
    }
    for (const Vec3& p : points) {
        if (!is_finite_vec(p)) {
            return;
        }
    }
    HairStrandControl strand;
    strand.positions = points;
    strand.prev_positions = points;
    strand.root_radius = (std::isfinite(root_radius) && root_radius > 0.0F) ? root_radius : 0.0004F;
    strand.tip_radius = (std::isfinite(tip_radius) && tip_radius > 0.0F) ? tip_radius : 0.0001F;
    strand.rest_lengths.reserve(points.size() - 1U);
    for (std::size_t i = 0U; i + 1U < points.size(); ++i) {
        const float seg = dist3(points[i], points[i + 1U]);
        strand.rest_lengths.push_back(std::max(seg, 1.0e-4F));
    }
    strands_.push_back(std::move(strand));
}

void GpuHairGroom::simulate_step(float dt_seconds, const HairSimParams& params) {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return;
    }
    const float dt = std::min(dt_seconds, 0.05F);
    const real_t dt2 = dt * dt;
    const real_t damping = clamp01(params.damping);
    const real_t stiff = clamp01(params.stiffness);
    const Vec3 grav = sanitize_vec(params.gravity);
    const Vec3 wind = sanitize_vec(params.wind);
    const int iters = std::clamp(params.constraint_iterations, 1, 16);

    for (HairStrandControl& s : strands_) {
        const std::size_t n = s.positions.size();
        if (n < 2U) {
            continue;
        }
        const Vec3 root = s.positions[0];
        for (std::size_t i = 1U; i < n; ++i) {
            const Vec3 cur = s.positions[i];
            const Vec3 prev = s.prev_positions[i];
            const real_t vx = (cur.x - prev.x) * damping;
            const real_t vy = (cur.y - prev.y) * damping;
            const real_t vz = (cur.z - prev.z) * damping;
            s.prev_positions[i] = cur;
            s.positions[i] = {
                cur.x + vx + (grav.x + wind.x) * dt2,
                cur.y + vy + (grav.y + wind.y) * dt2,
                cur.z + vz + (grav.z + wind.z) * dt2,
            };
        }

        for (int it = 0; it < iters; ++it) {
            s.positions[0] = root;
            for (std::size_t i = 0U; i + 1U < n; ++i) {
                const Vec3& p0 = s.positions[i];
                const Vec3& p1 = s.positions[i + 1U];
                const double dx = static_cast<double>(p1.x) - static_cast<double>(p0.x);
                const double dy = static_cast<double>(p1.y) - static_cast<double>(p0.y);
                const double dz = static_cast<double>(p1.z) - static_cast<double>(p0.z);
                const double d = std::hypot(dx, std::hypot(dy, dz));
                if (!std::isfinite(d) || d <= 1.0e-6) {
                    continue;
                }
                const double rest = s.rest_lengths[i];
                const double diff = ((d - rest) / d) * static_cast<double>(stiff);
                if (i == 0U) {
                    s.positions[1] = {static_cast<real_t>(static_cast<double>(p1.x) - dx * diff),
                                      static_cast<real_t>(static_cast<double>(p1.y) - dy * diff),
                                      static_cast<real_t>(static_cast<double>(p1.z) - dz * diff)};
                } else {
                    const double half = 0.5 * diff;
                    s.positions[i] = {static_cast<real_t>(static_cast<double>(p0.x) + dx * half),
                                      static_cast<real_t>(static_cast<double>(p0.y) + dy * half),
                                      static_cast<real_t>(static_cast<double>(p0.z) + dz * half)};
                    s.positions[i + 1U] = {
                        static_cast<real_t>(static_cast<double>(p1.x) - dx * half),
                        static_cast<real_t>(static_cast<double>(p1.y) - dy * half),
                        static_cast<real_t>(static_cast<double>(p1.z) - dz * half)};
                }
            }
        }
        s.positions[0] = root;
    }
}

MarschnerEvalResult
GpuHairGroom::evaluate_marschner(Vec3 tangent, Vec3 light_dir, Vec3 view_dir,
                                 const MarschnerHairMaterial& material) noexcept {
    MarschnerEvalResult out{};
    const Vec3 t = norm3(tangent, {0.0F, -1.0F, 0.0F});
    const Vec3 l = norm3(light_dir, {0.0F, 1.0F, 0.0F});
    const Vec3 v = norm3(view_dir, {0.0F, 0.0F, 1.0F});

    const float sin_tl = sanitize_clamp(dot3(t, l), -1.0F, 1.0F, 0.0F);
    const float sin_tv = sanitize_clamp(dot3(t, v), -1.0F, 1.0F, 0.0F);
    const float cos_tl = std::sqrt(std::max(0.0F, 1.0F - sin_tl * sin_tl));
    const float cos_tv = std::sqrt(std::max(0.0F, 1.0F - sin_tv * sin_tv));
    const float theta_l = slash::atan2(sin_tl, cos_tl);
    const float theta_v = slash::atan2(sin_tv, cos_tv);
    const float theta_h = 0.5F * (theta_l + theta_v);

    const float beta_r = sanitize_clamp(material.longitudinal_roughness, 0.05F, 1.0F, 0.25F);
    const float beta_az = sanitize_clamp(material.azimuthal_roughness, 0.05F, 1.0F, 0.35F);
    const float shift = sanitize_clamp(material.cuticle_shift_rad, -0.35F, 0.35F, 0.05F);

    const float m_r = gaussian_lobe(theta_h - shift, beta_r);
    const float m_tt = gaussian_lobe(theta_h + 0.5F * shift, beta_r * 0.65F);
    const float m_trt = gaussian_lobe(theta_h + 1.5F * shift, beta_r * 1.6F);

    const Vec3 lp{l.x - t.x * sin_tl, l.y - t.y * sin_tl, l.z - t.z * sin_tl};
    const Vec3 vp{v.x - t.x * sin_tv, v.y - t.y * sin_tv, v.z - t.z * sin_tv};
    const float cos_phi = sanitize_clamp(
        dot3(norm3(lp, {1.0F, 0.0F, 0.0F}), norm3(vp, {1.0F, 0.0F, 0.0F})), -1.0F, 1.0F, 0.0F);
    const float az_scale = 1.0F / (0.5F + 0.5F * beta_az);
    const float n_r = 0.25F * std::sqrt(std::max(0.0F, 0.5F * (1.0F + cos_phi)));
    const float n_tt = 0.5F * std::max(0.0F, -cos_phi) * az_scale;
    const float n_trt = (0.25F + 0.25F * std::max(0.0F, cos_phi)) * az_scale;

    const float ior = sanitize_clamp(material.ior, 1.1F, 2.5F, 1.55F);
    const float f0 = ((ior - 1.0F) / (ior + 1.0F)) * ((ior - 1.0F) / (ior + 1.0F));
    const float om = 1.0F - cos_tv;
    const float om5 = om * om * om * om * om;
    const float fresnel = clamp01(f0 + (1.0F - f0) * om5);

    for (std::size_t ch = 0U; ch < 3U; ++ch) {
        const float sigma = sanitize_clamp(material.melanin_absorption[ch], 0.01F, 20.0F, 0.2F);
        const float atten1 = slash::exp(-sigma * 1.2F);
        const float atten2 = slash::exp(-sigma * 2.4F);
        out.r_lobe[ch] = fresnel * m_r * n_r;
        out.tt_lobe[ch] = (1.0F - fresnel) * (1.0F - fresnel) * atten1 * m_tt * n_tt;
        out.trt_lobe[ch] = (1.0F - fresnel) * (1.0F - fresnel) * fresnel * atten2 * m_trt * n_trt;
        out.total[ch] = out.r_lobe[ch] + out.tt_lobe[ch] + out.trt_lobe[ch];
    }
    return out;
}

float GpuHairGroom::evaluate_deep_opacity_shadow(const DeepOpacityLayer& layer, float sample_depth,
                                                 float layer_thickness) noexcept {
    if (!std::isfinite(sample_depth) || !std::isfinite(layer.front_depth) ||
        !std::isfinite(layer_thickness) || layer_thickness <= 1.0e-5F) {
        return 1.0F;
    }
    const float rel = sample_depth - layer.front_depth;
    if (rel <= 0.0F) {
        return 1.0F;
    }
    const float idx_f = rel / layer_thickness;
    float accum = 0.0F;
    for (std::size_t i = 0U; i < 4U; ++i) {
        const float od = (std::isfinite(layer.optical_depth[i]) && layer.optical_depth[i] > 0.0F)
                             ? layer.optical_depth[i]
                             : 0.0F;
        if (idx_f >= static_cast<float>(i + 1U)) {
            accum += od;
        } else if (idx_f > static_cast<float>(i)) {
            accum += od * (idx_f - static_cast<float>(i));
        }
    }
    return clamp01(slash::exp(-std::min(accum, 40.0F)));
}

HairLodDecision GpuHairGroom::select_lod(float camera_distance, float card_switch_dist,
                                         float proxy_switch_dist) noexcept {
    HairLodDecision dec{};
    const float d =
        (std::isfinite(camera_distance) && camera_distance >= 0.0F) ? camera_distance : 0.0F;
    const float card_d =
        (std::isfinite(card_switch_dist) && card_switch_dist > 0.0F) ? card_switch_dist : 8.0F;
    const float proxy_d = std::max(
        (std::isfinite(proxy_switch_dist) && proxy_switch_dist > 0.0F) ? proxy_switch_dist : 24.0F,
        card_d);
    if (d >= proxy_d) {
        dec.mode = HairLodMode::ProxyMesh;
        dec.strand_keep_ratio = 0.0F;
        dec.width_scale = 4.0F;
    } else if (d >= card_d) {
        dec.mode = HairLodMode::Cards;
        dec.strand_keep_ratio = 0.25F;
        dec.width_scale = 2.0F;
    } else {
        dec.mode = HairLodMode::Strands;
        const float t = clamp01(d / std::max(card_d, 0.1F));
        dec.strand_keep_ratio = 1.0F - 0.5F * t;
        dec.width_scale = 1.0F + 0.5F * t;
    }
    return dec;
}

Result<GroomImportReport>
GpuHairGroom::import_groom_curves(const std::string& format_tag,
                                  const std::vector<std::vector<Vec3>>& curves) {
    if (format_tag != "alembic" && format_tag != "usd") {
        return make_error(ErrorCode::InvalidArgument,
                          "unsupported groom format (expected alembic or usd): " + format_tag);
    }
    if (curves.empty()) {
        return make_error(ErrorCode::InvalidArgument, "groom contains no curves");
    }
    GroomImportReport report;
    report.source_format = format_tag;
    GpuHairGroom tmp;
    for (const std::vector<Vec3>& c : curves) {
        const std::size_t before = tmp.strand_count();
        tmp.add_strand(c);
        if (tmp.strand_count() > before) {
            report.total_vertices += c.size();
        }
    }
    if (tmp.strand_count() == 0U) {
        return make_error(ErrorCode::InvalidArgument,
                          "groom curves need at least 2 finite control points");
    }
    report.strands = tmp.strands();
    return report;
}

void GpuParticleFluidSystem::spawn(GpuParticle3D particle) {
    if (particle.id == 0U) {
        if (next_id_ == 0U) {
            next_id_ = 1U;
        }
        particle.id = next_id_;
        next_id_ = (next_id_ == 0xFFFFFFFFU) ? 1U : (next_id_ + 1U);
    } else if (particle.id >= next_id_ && particle.id < 0xFFFFFFFFU) {
        next_id_ = particle.id + 1U;
    }
    particle.position = sanitize_vec(particle.position);
    particle.velocity = sanitize_vec(particle.velocity);
    particle.age = (std::isfinite(particle.age) && particle.age >= 0.0F) ? particle.age : 0.0F;
    particle.lifetime =
        (std::isfinite(particle.lifetime) && particle.lifetime > 0.0F) ? particle.lifetime : 1.0F;
    particle.size = (std::isfinite(particle.size) && particle.size > 0.0F) ? particle.size : 0.1F;
    particle.alive = true;
    particles_.push_back(particle);
}

std::size_t GpuParticleFluidSystem::alive_count() const noexcept {
    std::size_t n = 0U;
    for (const GpuParticle3D& p : particles_) {
        if (p.alive) {
            ++n;
        }
    }
    return n;
}

std::size_t GpuParticleFluidSystem::step_particles(float dt_seconds, Vec3 gravity,
                                                   std::uint32_t sub_spawn_count) {
    if (!std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return 0U;
    }
    const float dt = std::min(dt_seconds, 1.0F);
    const Vec3 g = sanitize_vec(gravity);
    const real_t dt_r = dt;
    std::vector<GpuParticle3D> newly_spawned;
    for (GpuParticle3D& p : particles_) {
        if (!p.alive) {
            continue;
        }
        if (!std::isfinite(p.age) || !std::isfinite(p.lifetime) || p.lifetime <= 0.0F) {
            p.alive = false;
            continue;
        }
        p.age += dt;
        p.velocity = {p.velocity.x + g.x * dt_r, p.velocity.y + g.y * dt_r,
                      p.velocity.z + g.z * dt_r};
        p.position = {p.position.x + p.velocity.x * dt_r, p.position.y + p.velocity.y * dt_r,
                      p.position.z + p.velocity.z * dt_r};
        if (p.age >= p.lifetime) {
            p.alive = false;
            if (p.sub_emitter_id != 0U && sub_spawn_count > 0U) {
                const std::uint32_t cnt = std::min(sub_spawn_count, 16U);
                for (std::uint32_t k = 0U; k < cnt; ++k) {
                    const float angle = static_cast<float>(k) * (2.0F * std::numbers::pi_v<float> /
                                                                 static_cast<float>(cnt));
                    const Vec2f cs = slash::cos_sin(angle);
                    GpuParticle3D child;
                    child.position = p.position;
                    child.velocity = {cs.x * 2.0F, 1.5F, cs.y * 2.0F};
                    child.lifetime = 0.5F;
                    child.size = p.size * 0.5F;
                    child.sub_emitter_id = 0U;
                    newly_spawned.push_back(child);
                }
            }
        }
    }
    for (const GpuParticle3D& child : newly_spawned) {
        spawn(child);
    }
    return newly_spawned.size();
}

std::vector<std::uint32_t> GpuParticleFluidSystem::radix_sort_back_to_front(Vec3 camera_pos) const {
    struct KeyIdx {
        std::uint32_t key = 0U;
        std::uint32_t idx = 0U;
    };
    const Vec3 cam = sanitize_vec(camera_pos);
    const double cam_x = cam.x;
    const double cam_y = cam.y;
    const double cam_z = cam.z;
    std::vector<KeyIdx> items;
    items.reserve(particles_.size());
    for (std::size_t i = 0U; i < particles_.size() && i <= 0xFFFFFFFFU; ++i) {
        if (!particles_[i].alive || !is_finite_vec(particles_[i].position)) {
            continue;
        }
        const double dx = static_cast<double>(particles_[i].position.x) - cam_x;
        const double dy = static_cast<double>(particles_[i].position.y) - cam_y;
        const double dz = static_cast<double>(particles_[i].position.z) - cam_z;
        const double d2 = dx * dx + dy * dy + dz * dz;
        const double scaled = std::isfinite(d2) ? std::clamp(d2 * 100.0, 0.0, 4.0e9) : 0.0;
        const auto quantized = static_cast<std::uint32_t>(scaled);
        items.push_back({~quantized, static_cast<std::uint32_t>(i)});
    }
    if (items.size() <= 1U) {
        std::vector<std::uint32_t> out;
        if (!items.empty()) {
            out.push_back(items[0].idx);
        }
        return out;
    }

    std::vector<KeyIdx> tmp(items.size());
    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        std::array<std::size_t, 256U> counts{};
        for (const KeyIdx& it : items) {
            ++counts[(it.key >> shift) & 0xFFU];
        }
        std::size_t sum = 0U;
        for (std::size_t& c : counts) {
            const std::size_t prev = c;
            c = sum;
            sum += prev;
        }
        for (const KeyIdx& it : items) {
            const std::uint32_t bucket = (it.key >> shift) & 0xFFU;
            tmp[counts[bucket]++] = it;
        }
        items.swap(tmp);
    }

    std::vector<std::uint32_t> order;
    order.reserve(items.size());
    for (const KeyIdx& it : items) {
        order.push_back(it.idx);
    }
    return order;
}

std::vector<ParticleRibbonVertex>
GpuParticleFluidSystem::build_ribbon_trail(const std::vector<Vec3>& trail_points, Vec3 camera_pos,
                                           float half_width) {
    std::vector<ParticleRibbonVertex> verts;
    if (trail_points.size() < 2U) {
        return verts;
    }
    const float hw = (std::isfinite(half_width) && half_width > 0.0F) ? half_width : 0.1F;
    const real_t hw_r = hw;
    verts.reserve(trail_points.size() * 2U);
    const auto denom = static_cast<float>(trail_points.size() - 1U);
    for (std::size_t i = 0U; i < trail_points.size(); ++i) {
        const Vec3& p = trail_points[i];
        const Vec3& prev = trail_points[i > 0U ? i - 1U : 0U];
        const Vec3& next = trail_points[i + 1U < trail_points.size() ? i + 1U : i];
        const Vec3 tangent =
            norm3({next.x - prev.x, next.y - prev.y, next.z - prev.z}, {0.0F, 0.0F, 1.0F});
        const Vec3 to_cam =
            norm3({camera_pos.x - p.x, camera_pos.y - p.y, camera_pos.z - p.z}, {0.0F, 1.0F, 0.0F});
        const Vec3 side = norm3(cross3(tangent, to_cam), {1.0F, 0.0F, 0.0F});
        const float u = static_cast<float>(i) / denom;
        verts.push_back({{p.x - side.x * hw_r, p.y - side.y * hw_r, p.z - side.z * hw_r}, u, 0.0F});
        verts.push_back({{p.x + side.x * hw_r, p.y + side.y * hw_r, p.z + side.z * hw_r}, u, 1.0F});
    }
    return verts;
}

void GpuParticleFluidSystem::step_pbf_fluid(std::vector<PbfFluidParticle>& particles,
                                            float dt_seconds, float smoothing_radius,
                                            float rest_density) {
    if (particles.empty() || !std::isfinite(dt_seconds) || dt_seconds <= 0.0F) {
        return;
    }
    const float h =
        (std::isfinite(smoothing_radius) && smoothing_radius > 0.01F) ? smoothing_radius : 0.25F;
    const double h_d = h;
    const double h2 = h_d * h_d;
    const float rho0 =
        (std::isfinite(rest_density) && rest_density > 1.0F) ? rest_density : 1000.0F;
    const float dt = std::clamp(dt_seconds, 1.0e-4F, 0.033F);
    const real_t dt_r = dt;

    std::vector<Vec3> predicted(particles.size());
    for (std::size_t i = 0U; i < particles.size(); ++i) {
        particles[i].position = sanitize_vec(particles[i].position);
        particles[i].velocity = sanitize_vec(particles[i].velocity);
        particles[i].velocity.y -= 9.81F * dt_r;
        predicted[i] = {
            particles[i].position.x + particles[i].velocity.x * dt_r,
            particles[i].position.y + particles[i].velocity.y * dt_r,
            particles[i].position.z + particles[i].velocity.z * dt_r,
        };
    }

    const std::size_t n = particles.size();
    std::vector<Vec3> corr(n, {0.0F, 0.0F, 0.0F});
    for (std::size_t i = 0U; i < n; ++i) {
        double rho = 0.0;
        double cx = 0.0;
        double cy = 0.0;
        double cz = 0.0;
        std::size_t neighbors = 0U;
        for (std::size_t j = 0U; j < n; ++j) {
            const double dx =
                static_cast<double>(predicted[i].x) - static_cast<double>(predicted[j].x);
            const double dy =
                static_cast<double>(predicted[i].y) - static_cast<double>(predicted[j].y);
            const double dz =
                static_cast<double>(predicted[i].z) - static_cast<double>(predicted[j].z);
            const double r2 = dx * dx + dy * dy + dz * dz;
            if (r2 < h2) {
                const double w = (h2 - r2) / h2;
                rho += static_cast<double>(rho0) * 0.5 * w * w * w;
                if (i != j && r2 > 1.0e-10) {
                    const double r = std::sqrt(r2);
                    const double push = (h_d - r) * 0.25;
                    cx += (dx / r) * push;
                    cy += (dy / r) * push;
                    cz += (dz / r) * push;
                    ++neighbors;
                }
            }
        }
        particles[i].density = static_cast<float>(rho);
        if (neighbors > 0U) {
            const double inv_nb = 1.0 / static_cast<double>(neighbors);
            corr[i] = {static_cast<real_t>(cx * inv_nb), static_cast<real_t>(cy * inv_nb),
                       static_cast<real_t>(cz * inv_nb)};
        }
    }

    const real_t zero = 0.0F;
    for (std::size_t i = 0U; i < n; ++i) {
        const Vec3 next_pos{predicted[i].x + corr[i].x, std::max(zero, predicted[i].y + corr[i].y),
                            predicted[i].z + corr[i].z};
        particles[i].velocity = {
            (next_pos.x - particles[i].position.x) / dt_r,
            (next_pos.y - particles[i].position.y) / dt_r,
            (next_pos.z - particles[i].position.z) / dt_r,
        };
        particles[i].position = next_pos;
    }
}

}
