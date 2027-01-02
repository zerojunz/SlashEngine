#include "slash/render/rt_production.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace slash::render {
namespace {

[[nodiscard]] double aabb_volume(const Vec3& bmin, const Vec3& bmax) noexcept {
    const double min_x = bmin.x;
    const double min_y = bmin.y;
    const double min_z = bmin.z;
    const double max_x = bmax.x;
    const double max_y = bmax.y;
    const double max_z = bmax.z;
    if (!std::isfinite(min_x) || !std::isfinite(min_y) || !std::isfinite(min_z) ||
        !std::isfinite(max_x) || !std::isfinite(max_y) || !std::isfinite(max_z)) {
        return 0.0;
    }
    const double dx = std::max(0.0, max_x - min_x);
    const double dy = std::max(0.0, max_y - min_y);
    const double dz = std::max(0.0, max_z - min_z);
    return dx * dy * dz;
}

[[nodiscard]] std::uint32_t next_rng(std::uint32_t& state) noexcept {
    std::uint32_t x = state == 0U ? 0x9E3779B9U : state;
    x ^= x << 13U;
    x ^= x >> 17U;
    x ^= x << 5U;
    state = x;
    return x;
}

[[nodiscard]] float rand01(std::uint32_t& state) noexcept {
    return static_cast<float>(next_rng(state) & 0x00FFFFFFU) / 16777216.0F;
}

[[nodiscard]] float luminance(const std::array<float, 3>& rgb) noexcept {
    return 0.2126F * rgb[0] + 0.7152F * rgb[1] + 0.0722F * rgb[2];
}

[[nodiscard]] float dot_n(const Vec3& a, const Vec3& b) noexcept {
    const double ax = a.x;
    const double ay = a.y;
    const double az = a.z;
    const double bx = b.x;
    const double by = b.y;
    const double bz = b.z;
    return static_cast<float>(ax * bx + ay * by + az * bz);
}

[[nodiscard]] SvgfConfig sanitize_svgf(const SvgfConfig& in) noexcept {
    SvgfConfig cfg = in;
    cfg.temporal_alpha = (std::isfinite(cfg.temporal_alpha) && cfg.temporal_alpha > 0.0F)
                             ? std::clamp(cfg.temporal_alpha, 0.01F, 1.0F)
                             : 0.2F;
    cfg.depth_reject_rel = (std::isfinite(cfg.depth_reject_rel) && cfg.depth_reject_rel > 0.0F)
                               ? std::clamp(cfg.depth_reject_rel, 0.001F, 2.0F)
                               : 0.1F;
    cfg.normal_reject_dot = std::isfinite(cfg.normal_reject_dot)
                                ? std::clamp(cfg.normal_reject_dot, 0.0F, 0.999F)
                                : 0.85F;
    cfg.sigma_luma = (std::isfinite(cfg.sigma_luma) && cfg.sigma_luma > 0.01F)
                         ? std::clamp(cfg.sigma_luma, 0.01F, 64.0F)
                         : 4.0F;
    cfg.sigma_normal = (std::isfinite(cfg.sigma_normal) && cfg.sigma_normal > 1.0F)
                           ? std::clamp(cfg.sigma_normal, 1.0F, 512.0F)
                           : 128.0F;
    cfg.sigma_depth = (std::isfinite(cfg.sigma_depth) && cfg.sigma_depth > 0.01F)
                          ? std::clamp(cfg.sigma_depth, 0.01F, 64.0F)
                          : 1.0F;
    cfg.atrous_iterations = std::clamp(cfg.atrous_iterations, 0U, 5U);
    return cfg;
}

}

void RtBlasRefitManager::upsert_mesh(const BlasMeshDesc& desc) {
    if (desc.mesh_id == 0U || desc.vertex_count == 0U || desc.index_count < 3U) {
        return;
    }
    const auto it = entries_.find(desc.mesh_id);
    if (it == entries_.end()) {
        Entry e;
        e.desc = desc;
        e.built = false;
        e.compacted = false;
        e.dirty_vertices = true;
        e.topology_changed = true;
        entries_.emplace(desc.mesh_id, e);
        return;
    }
    Entry& e = it->second;
    const bool topo = (e.desc.vertex_count != desc.vertex_count) ||
                      (e.desc.index_count != desc.index_count) ||
                      (e.desc.allow_update != desc.allow_update);
    e.desc = desc;
    e.dirty_vertices = true;
    if (topo) {
        e.topology_changed = true;
        e.built = false;
        e.compacted = false;
    }
}

bool RtBlasRefitManager::remove_mesh(std::uint64_t mesh_id) {
    return entries_.erase(mesh_id) > 0U;
}

BlasFramePlan RtBlasRefitManager::plan_frame_updates(float refit_distortion_limit) {
    const double limit = (std::isfinite(refit_distortion_limit) && refit_distortion_limit > 1.0F)
                             ? static_cast<double>(refit_distortion_limit)
                             : 2.0;
    BlasFramePlan plan;
    for (auto& [id, e] : entries_) {
        const std::uint64_t est_bytes = static_cast<std::uint64_t>(e.desc.vertex_count) * 48ULL +
                                        static_cast<std::uint64_t>(e.desc.index_count) * 16ULL;
        const double cur_vol = std::max(aabb_volume(e.desc.bounds_min, e.desc.bounds_max), 1.0e-6);

        if (!e.built || e.topology_changed) {
            plan.builds.push_back(BlasCommand{
                .mesh_id = id,
                .action = BlasActionKind::Build,
                .estimated_bytes = est_bytes,
            });
            e.built = true;
            e.topology_changed = false;
            e.dirty_vertices = false;
            e.compacted = false;
            e.built_volume = cur_vol;
            continue;
        }

        if (e.dirty_vertices) {
            const double ratio =
                std::max(cur_vol / std::max(e.built_volume, 1.0e-6), e.built_volume / cur_vol);
            if (e.desc.allow_update && ratio <= limit) {
                plan.refits.push_back(BlasCommand{
                    .mesh_id = id,
                    .action = BlasActionKind::Refit,
                    .estimated_bytes = est_bytes / 4ULL,
                });
                e.dirty_vertices = false;
            } else {
                plan.builds.push_back(BlasCommand{
                    .mesh_id = id,
                    .action = BlasActionKind::Build,
                    .estimated_bytes = est_bytes,
                });
                e.dirty_vertices = false;
                e.compacted = false;
                e.built_volume = cur_vol;
            }
            continue;
        }

        if (e.desc.allow_compaction && !e.desc.allow_update && !e.compacted) {
            plan.compactions.push_back(BlasCommand{
                .mesh_id = id,
                .action = BlasActionKind::Compact,
                .estimated_bytes = est_bytes / 2ULL,
            });
            e.compacted = true;
        }
    }

    if (!plan.builds.empty() || !plan.refits.empty()) {
        ++plan.coalesced_barriers;
    }
    if (!plan.compactions.empty()) {
        ++plan.coalesced_barriers;
    }
    return plan;
}

float compute_ray_differential_mip(float hit_distance, float ray_spread_angle_rad,
                                   float surface_ndotv, float texels_per_meter,
                                   std::uint32_t mip_count) noexcept {
    if (mip_count <= 1U || !std::isfinite(hit_distance) || !std::isfinite(ray_spread_angle_rad) ||
        !std::isfinite(surface_ndotv) || !std::isfinite(texels_per_meter)) {
        return 0.0F;
    }
    const float dist = std::max(hit_distance, 0.0F);
    const float spread = std::max(ray_spread_angle_rad, 0.0F);
    const float ndv = std::clamp(std::fabs(surface_ndotv), 0.1F, 1.0F);
    const float tpm = std::max(texels_per_meter, 1.0e-3F);
    const float footprint_texels = (dist * spread * tpm) / ndv;
    if (footprint_texels <= 1.0F) {
        return 0.0F;
    }
    const float lod = slash::ln(footprint_texels) * std::numbers::log2e_v<float>;
    return std::clamp(lod, 0.0F, static_cast<float>(mip_count - 1U));
}

bool GpuRestirResampler::update_reservoir(RestirReservoir& r, const RestirSample& candidate,
                                          float weight, std::uint32_t& rng_state) noexcept {
    ++r.sample_count;
    if (!std::isfinite(weight) || weight <= 0.0F) {
        return false;
    }
    r.weight_sum += weight;
    const float prob = weight / r.weight_sum;
    if (rand01(rng_state) < prob) {
        r.sample = candidate;
        return true;
    }
    return false;
}

void GpuRestirResampler::finalize_reservoir(RestirReservoir& r) noexcept {
    if (r.sample_count == 0U || !std::isfinite(r.sample.target_pdf) ||
        r.sample.target_pdf <= 1.0e-7F || !std::isfinite(r.weight_sum)) {
        r.final_weight = 0.0F;
        return;
    }
    r.final_weight = r.weight_sum / (static_cast<float>(r.sample_count) * r.sample.target_pdf);
}

RestirReservoir GpuRestirResampler::combine_reservoirs(const RestirReservoir& current,
                                                       const RestirReservoir& neighbor,
                                                       float neighbor_target_pdf,
                                                       std::uint32_t max_confidence,
                                                       std::uint32_t& rng_state) noexcept {
    const std::uint32_t cap = std::max(max_confidence, 1U);
    const std::uint32_t m_cur = std::min(current.sample_count, cap);
    const std::uint32_t m_nbr = std::min(neighbor.sample_count, cap);

    RestirReservoir out{};
    const float w_cur =
        (std::isfinite(current.final_weight) && std::isfinite(current.sample.target_pdf))
            ? current.sample.target_pdf * current.final_weight * static_cast<float>(m_cur)
            : 0.0F;
    const float p_nbr = (std::isfinite(neighbor_target_pdf) && neighbor_target_pdf > 0.0F)
                            ? neighbor_target_pdf
                            : 0.0F;
    const float w_nbr = std::isfinite(neighbor.final_weight)
                            ? p_nbr * neighbor.final_weight * static_cast<float>(m_nbr)
                            : 0.0F;

    if (w_cur > 0.0F) {
        update_reservoir(out, current.sample, w_cur, rng_state);
    }
    if (w_nbr > 0.0F) {
        RestirSample shifted = neighbor.sample;
        shifted.target_pdf = p_nbr;
        update_reservoir(out, shifted, w_nbr, rng_state);
    }
    out.sample_count = std::min(m_cur + m_nbr, cap);
    finalize_reservoir(out);
    return out;
}

SvgfDenoiser::SvgfDenoiser(const SvgfConfig& config) noexcept : config_(sanitize_svgf(config)) {}

std::vector<std::array<float, 3>>
SvgfDenoiser::denoise_frame(std::uint32_t width, std::uint32_t height,
                            const std::vector<SvgfPixelInput>& current,
                            std::vector<SvgfHistoryPixel>& history) const {
    if (width == 0U || height == 0U || width > 16384U || height > 16384U) {
        return {};
    }
    const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (current.size() != n) {
        return {};
    }
    std::vector<std::array<float, 3>> ping(n, {0.0F, 0.0F, 0.0F});
    const bool valid_history = history.size() == n;
    std::vector<SvgfHistoryPixel> next_history(n);
    std::vector<float> variance(n, 0.0F);

    for (std::uint32_t y = 0U; y < height; ++y) {
        for (std::uint32_t x = 0U; x < width; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                    static_cast<std::size_t>(x);
            const SvgfPixelInput& cur = current[idx];
            const std::array<float, 3> cur_rad{
                std::isfinite(cur.radiance[0]) ? std::max(0.0F, cur.radiance[0]) : 0.0F,
                std::isfinite(cur.radiance[1]) ? std::max(0.0F, cur.radiance[1]) : 0.0F,
                std::isfinite(cur.radiance[2]) ? std::max(0.0F, cur.radiance[2]) : 0.0F,
            };
            const float cur_l = luminance(cur_rad);
            const float cur_l2 = cur_l * cur_l;

            bool accepted = false;
            SvgfHistoryPixel prev{};
            if (valid_history && std::isfinite(cur.motion_x) && std::isfinite(cur.motion_y)) {
                const double raw_px = static_cast<double>(x) - static_cast<double>(cur.motion_x);
                const double raw_py = static_cast<double>(y) - static_cast<double>(cur.motion_y);
                if (raw_px >= -0.5 && raw_px < static_cast<double>(width) - 0.5 && raw_py >= -0.5 &&
                    raw_py < static_cast<double>(height) - 0.5) {
                    const auto px = static_cast<std::uint32_t>(std::lround(raw_px));
                    const auto py = static_cast<std::uint32_t>(std::lround(raw_py));
                    if (px < width && py < height) {
                        const std::size_t pidx =
                            static_cast<std::size_t>(py) * static_cast<std::size_t>(width) +
                            static_cast<std::size_t>(px);
                        prev = history[pidx];
                        const float rel_d = std::fabs(cur.depth - prev.depth) /
                                            std::max(std::fabs(cur.depth), 1.0e-3F);
                        const float ndot = dot_n(cur.normal, prev.normal);
                        if (prev.history_length > 0.0F && std::isfinite(rel_d) &&
                            std::isfinite(ndot) && rel_d <= config_.depth_reject_rel &&
                            ndot >= config_.normal_reject_dot) {
                            accepted = true;
                        }
                    }
                }
            }

            SvgfHistoryPixel out_h;
            out_h.normal = cur.normal;
            out_h.depth = cur.depth;
            if (accepted) {
                const float hlen = std::min(prev.history_length + 1.0F, 32.0F);
                const float alpha = std::max(config_.temporal_alpha, 1.0F / hlen);
                for (std::size_t c = 0U; c < 3U; ++c) {
                    out_h.radiance[c] = prev.radiance[c] * (1.0F - alpha) + cur_rad[c] * alpha;
                }
                out_h.moment1 = prev.moment1 * (1.0F - alpha) + cur_l * alpha;
                out_h.moment2 = prev.moment2 * (1.0F - alpha) + cur_l2 * alpha;
                out_h.history_length = hlen;
            } else {
                out_h.radiance = cur_rad;
                out_h.moment1 = cur_l;
                out_h.moment2 = cur_l2;
                out_h.history_length = 1.0F;
            }
            variance[idx] = std::max(0.0F, out_h.moment2 - out_h.moment1 * out_h.moment1);
            ping[idx] = out_h.radiance;
            next_history[idx] = out_h;
        }
    }

    for (std::uint32_t y = 0U; y < height; ++y) {
        for (std::uint32_t x = 0U; x < width; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                                    static_cast<std::size_t>(x);
            if (next_history[idx].history_length >= 4.0F) {
                continue;
            }
            const SvgfPixelInput& c_in = current[idx];
            float sum_m1 = 0.0F;
            float sum_m2 = 0.0F;
            float sum_w = 0.0F;
            for (int ky = -1; ky <= 1; ++ky) {
                const int ny = static_cast<int>(y) + ky;
                if (ny < 0 || ny >= static_cast<int>(height)) {
                    continue;
                }
                for (int kx = -1; kx <= 1; ++kx) {
                    const int nx = static_cast<int>(x) + kx;
                    if (nx < 0 || nx >= static_cast<int>(width)) {
                        continue;
                    }
                    const std::size_t nidx =
                        static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) +
                        static_cast<std::size_t>(nx);
                    const float dd = std::fabs(c_in.depth - current[nidx].depth) /
                                     std::max(config_.sigma_depth * std::fabs(c_in.depth), 1.0e-3F);
                    const float ndot =
                        std::clamp(dot_n(c_in.normal, current[nidx].normal), 0.0F, 1.0F);
                    const float wn =
                        ndot > 1.0e-4F ? slash::exp(config_.sigma_normal * slash::ln(ndot)) : 0.0F;
                    const float w = slash::exp(-std::min(dd, 32.0F)) * wn;
                    sum_m1 += next_history[nidx].moment1 * w;
                    sum_m2 += next_history[nidx].moment2 * w;
                    sum_w += w;
                }
            }
            if (sum_w > 1.0e-6F) {
                const float m1 = sum_m1 / sum_w;
                const float m2 = sum_m2 / sum_w;
                variance[idx] = std::max(0.0F, m2 - m1 * m1);
            }
        }
    }

    constexpr float kKernel[3] = {1.0F, 2.0F / 3.0F, 1.0F / 6.0F};
    std::vector<std::array<float, 3>> pong(n, {0.0F, 0.0F, 0.0F});
    for (std::uint32_t iter = 0U; iter < config_.atrous_iterations; ++iter) {
        const int step = 1 << iter;
        for (std::uint32_t y = 0U; y < height; ++y) {
            for (std::uint32_t x = 0U; x < width; ++x) {
                const std::size_t idx =
                    static_cast<std::size_t>(y) * static_cast<std::size_t>(width) +
                    static_cast<std::size_t>(x);
                const float l_center = luminance(ping[idx]);
                const float std_dev = std::sqrt(variance[idx]) + 1.0e-3F;
                const float l_denom = config_.sigma_luma * std_dev;
                const SvgfPixelInput& c_in = current[idx];

                std::array<float, 3> sum{0.0F, 0.0F, 0.0F};
                float w_sum = 0.0F;
                for (int ky = -1; ky <= 1; ++ky) {
                    const int ny = static_cast<int>(y) + ky * step;
                    if (ny < 0 || ny >= static_cast<int>(height)) {
                        continue;
                    }
                    for (int kx = -1; kx <= 1; ++kx) {
                        const int nx = static_cast<int>(x) + kx * step;
                        if (nx < 0 || nx >= static_cast<int>(width)) {
                            continue;
                        }
                        const std::size_t nidx =
                            static_cast<std::size_t>(ny) * static_cast<std::size_t>(width) +
                            static_cast<std::size_t>(nx);
                        const float kw = kKernel[std::abs(kx)] * kKernel[std::abs(ky)];
                        const float dl = std::fabs(l_center - luminance(ping[nidx])) / l_denom;
                        const float dd =
                            std::fabs(c_in.depth - current[nidx].depth) /
                            std::max(config_.sigma_depth * std::fabs(c_in.depth), 1.0e-3F);
                        const float ndot =
                            std::clamp(dot_n(c_in.normal, current[nidx].normal), 0.0F, 1.0F);
                        const float wn = ndot > 1.0e-4F
                                             ? slash::exp(config_.sigma_normal * slash::ln(ndot))
                                             : 0.0F;
                        const float w = kw * slash::exp(-std::min(dl + dd, 32.0F)) * wn;
                        sum[0] += ping[nidx][0] * w;
                        sum[1] += ping[nidx][1] * w;
                        sum[2] += ping[nidx][2] * w;
                        w_sum += w;
                    }
                }
                if (w_sum > 1.0e-6F) {
                    pong[idx] = {sum[0] / w_sum, sum[1] / w_sum, sum[2] / w_sum};
                } else {
                    pong[idx] = ping[idx];
                }
            }
        }
        ping.swap(pong);
    }

    history = std::move(next_history);
    return ping;
}

}
