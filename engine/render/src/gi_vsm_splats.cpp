#include "slash/render/gi_vsm_splats.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

namespace slash::render {
namespace {

[[nodiscard]] bool is_finite_vec(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] std::uint32_t float_to_sortable_u32(float f) noexcept {
    float clean = std::isfinite(f) ? f : std::numeric_limits<float>::max();
    if (clean == 0.0F) {
        clean = 0.0F;
    }
    const auto bits = std::bit_cast<std::uint32_t>(clean);
    const std::uint32_t mask = (bits & 0x80000000U) != 0U ? 0xFFFFFFFFU : 0x80000000U;
    return bits ^ mask;
}

[[nodiscard]] std::int32_t clamp_brick_index(double v) noexcept {
    if (!std::isfinite(v)) {
        return 0;
    }
    const double clamped = std::clamp(std::floor(v), -100000.0, 100000.0);
    return static_cast<std::int32_t>(clamped);
}

}

SdfgiBrickUpdater::SdfgiBrickUpdater(float base_brick_size, std::uint8_t cascade_count) noexcept
    : base_brick_size_((std::isfinite(base_brick_size) && base_brick_size >= 0.1F)
                           ? std::clamp(base_brick_size, 0.1F, 1024.0F)
                           : 2.0F),
      cascade_count_(std::clamp<std::uint8_t>(cascade_count, 1U, 6U)) {}

float SdfgiBrickUpdater::brick_size_for_cascade(std::uint8_t cascade) const noexcept {
    const std::uint8_t c =
        std::min<std::uint8_t>(cascade, static_cast<std::uint8_t>(cascade_count_ - 1U));
    return base_brick_size_ * static_cast<float>(1U << c);
}

std::size_t SdfgiBrickUpdater::mark_aabb_dirty(const Vec3& bmin, const Vec3& bmax) {
    if (!is_finite_vec(bmin) || !is_finite_vec(bmax)) {
        return 0U;
    }
    const double min_x = std::min<double>(bmin.x, bmax.x);
    const double min_y = std::min<double>(bmin.y, bmax.y);
    const double min_z = std::min<double>(bmin.z, bmax.z);
    const double max_x = std::max<double>(bmin.x, bmax.x);
    const double max_y = std::max<double>(bmin.y, bmax.y);
    const double max_z = std::max<double>(bmin.z, bmax.z);

    std::size_t marked = 0U;
    for (std::uint8_t c = 0U; c < cascade_count_; ++c) {
        const double bsize = brick_size_for_cascade(c);
        const std::int32_t ix0 = clamp_brick_index(min_x / bsize);
        const std::int32_t iy0 = clamp_brick_index(min_y / bsize);
        const std::int32_t iz0 = clamp_brick_index(min_z / bsize);
        const std::int32_t raw_ix1 = clamp_brick_index(max_x / bsize);
        const std::int32_t raw_iy1 = clamp_brick_index(max_y / bsize);
        const std::int32_t raw_iz1 = clamp_brick_index(max_z / bsize);
        const std::int32_t ix1 = std::min(raw_ix1, ix0 + 16);
        const std::int32_t iy1 = std::min(raw_iy1, iy0 + 16);
        const std::int32_t iz1 = std::min(raw_iz1, iz0 + 16);
        if (ix1 < raw_ix1 || iy1 < raw_iy1 || iz1 < raw_iz1) {
            ++truncated_updates_;
        }
        for (std::int32_t bz = iz0; bz <= iz1; ++bz) {
            for (std::int32_t by = iy0; by <= iy1; ++by) {
                for (std::int32_t bx = ix0; bx <= ix1; ++bx) {
                    const SdfgiBrickCoord coord{.bx = bx, .by = by, .bz = bz, .cascade = c};
                    if (dirty_bricks_.insert(coord).second) {
                        ++marked;
                    }
                }
            }
        }
    }
    return marked;
}

std::size_t SdfgiBrickUpdater::update_object(const SdfgiDynamicObject& obj) {
    if (obj.object_id == 0U || !is_finite_vec(obj.bounds_min) || !is_finite_vec(obj.bounds_max)) {
        return 0U;
    }
    std::size_t marked = 0U;
    if (const auto it = objects_.find(obj.object_id); it != objects_.end()) {
        marked += mark_aabb_dirty(it->second.bounds_min, it->second.bounds_max);
    }
    marked += mark_aabb_dirty(obj.bounds_min, obj.bounds_max);
    objects_[obj.object_id] = obj;
    return marked;
}

std::size_t SdfgiBrickUpdater::remove_object(std::uint64_t object_id) {
    const auto it = objects_.find(object_id);
    if (it == objects_.end()) {
        return 0U;
    }
    const std::size_t marked = mark_aabb_dirty(it->second.bounds_min, it->second.bounds_max);
    objects_.erase(it);
    return marked;
}

std::vector<SdfgiBrickCoord> SdfgiBrickUpdater::consume_dirty_bricks() {
    std::vector<SdfgiBrickCoord> out;
    out.reserve(dirty_bricks_.size());
    for (const SdfgiBrickCoord& coord : dirty_bricks_) {
        out.push_back(coord);
    }
    dirty_bricks_.clear();
    return out;
}

VirtualShadowMapPool::VirtualShadowMapPool(std::uint32_t max_physical_pages) noexcept
    : max_pages_(std::clamp(max_physical_pages, 1U, 4096U)) {}

const VsmPhysicalPage* VirtualShadowMapPool::request_page(VsmPageCoord coord,
                                                          std::uint64_t frame_index) {
    if (const auto it = pages_.find(coord); it != pages_.end()) {
        it->second.last_used_frame = std::max(it->second.last_used_frame, frame_index);
        return &it->second;
    }
    std::uint32_t slot = 0U;
    if (pages_.size() >= max_pages_) {
        auto victim = pages_.begin();
        for (auto it = std::next(pages_.begin()); it != pages_.end(); ++it) {
            if (it->second.last_used_frame < victim->second.last_used_frame ||
                (it->second.last_used_frame == victim->second.last_used_frame &&
                 it->first < victim->first)) {
                victim = it;
            }
        }
        slot = victim->second.physical_slot;
        pages_.erase(victim);
        ++evictions_;
    } else {
        slot = next_slot_++;
    }
    VsmPhysicalPage page;
    page.coord = coord;
    page.physical_slot = slot;
    page.last_used_frame = frame_index;
    page.static_cached = false;
    page.dynamic_dirty = true;
    const auto [ins, ok] = pages_.emplace(coord, page);
    (void)ok;
    return &ins->second;
}

bool VirtualShadowMapPool::mark_static_cached(VsmPageCoord coord) {
    const auto it = pages_.find(coord);
    if (it == pages_.end()) {
        return false;
    }
    it->second.static_cached = true;
    it->second.dynamic_dirty = false;
    return true;
}

bool VirtualShadowMapPool::clear_dynamic_dirty(VsmPageCoord coord) {
    const auto it = pages_.find(coord);
    if (it == pages_.end()) {
        return false;
    }
    it->second.dynamic_dirty = false;
    return true;
}

std::size_t VirtualShadowMapPool::invalidate_dynamic_pages(std::uint32_t clipmap,
                                                           std::int32_t min_px, std::int32_t min_py,
                                                           std::int32_t max_px,
                                                           std::int32_t max_py) {
    if (min_px > max_px) {
        std::swap(min_px, max_px);
    }
    if (min_py > max_py) {
        std::swap(min_py, max_py);
    }
    std::size_t dirty = 0U;
    for (auto& [coord, page] : pages_) {
        if (coord.clipmap == clipmap && coord.page_x >= min_px && coord.page_x <= max_px &&
            coord.page_y >= min_py && coord.page_y <= max_py) {
            page.dynamic_dirty = true;
            ++dirty;
        }
    }
    return dirty;
}

float compute_pcss_penumbra_radius(float receiver_depth, float avg_blocker_depth,
                                   float light_angular_size) noexcept {
    if (!std::isfinite(receiver_depth) || !std::isfinite(avg_blocker_depth) ||
        !std::isfinite(light_angular_size) || avg_blocker_depth <= 1.0e-5F ||
        receiver_depth <= avg_blocker_depth || light_angular_size <= 0.0F) {
        return 0.0F;
    }
    const double r =
        ((static_cast<double>(receiver_depth) - static_cast<double>(avg_blocker_depth)) /
         static_cast<double>(avg_blocker_depth)) *
        static_cast<double>(light_angular_size);
    if (!std::isfinite(r) || r <= 0.0) {
        return 0.0F;
    }
    const double max_f = static_cast<double>(std::numeric_limits<float>::max());
    return static_cast<float>(std::min(r, max_f));
}

SplatTileSortResult radix_sort_and_bin_splats(const std::vector<GaussianSplatInput>& splats,
                                              std::uint32_t viewport_width,
                                              std::uint32_t viewport_height,
                                              std::uint32_t tile_size) {
    SplatTileSortResult res;
    const std::size_t n = splats.size();
    const std::uint32_t ts = std::clamp(tile_size, 4U, 64U);
    const std::uint32_t vw = std::min(viewport_width, 16384U);
    const std::uint32_t vh = std::min(viewport_height, 16384U);
    const std::uint32_t tiles_x = vw > 0U ? (vw + ts - 1U) / ts : 1U;
    const std::uint32_t tiles_y = vh > 0U ? (vh + ts - 1U) / ts : 1U;
    res.tile_counts.assign(static_cast<std::size_t>(tiles_x) * static_cast<std::size_t>(tiles_y),
                           0U);
    if (n == 0U) {
        return res;
    }

    struct KeyIdx {
        std::uint32_t key = 0U;
        std::uint32_t idx = 0U;
    };
    std::vector<KeyIdx> cur(n);
    std::vector<KeyIdx> tmp(n);
    for (std::size_t i = 0U; i < n; ++i) {
        cur[i] = {.key = float_to_sortable_u32(splats[i].view_depth),
                  .idx = static_cast<std::uint32_t>(i)};
    }

    for (std::uint32_t shift = 0U; shift < 32U; shift += 8U) {
        std::array<std::size_t, 256> counts{};
        for (const KeyIdx& ki : cur) {
            ++counts[(ki.key >> shift) & 0xFFU];
        }
        std::size_t offset = 0U;
        for (std::size_t& c : counts) {
            const std::size_t prev = c;
            c = offset;
            offset += prev;
        }
        for (const KeyIdx& ki : cur) {
            const std::uint32_t bucket = (ki.key >> shift) & 0xFFU;
            tmp[counts[bucket]++] = ki;
        }
        cur.swap(tmp);
    }

    res.sorted_indices.reserve(n);
    for (const KeyIdx& ki : cur) {
        res.sorted_indices.push_back(ki.idx);
        const GaussianSplatInput& sp = splats[ki.idx];
        if (!std::isfinite(sp.screen_x) || !std::isfinite(sp.screen_y) ||
            !std::isfinite(sp.screen_radius) || sp.screen_radius <= 0.0F || vw == 0U || vh == 0U) {
            continue;
        }
        const float x0 = sp.screen_x - sp.screen_radius;
        const float x1 = sp.screen_x + sp.screen_radius;
        const float y0 = sp.screen_y - sp.screen_radius;
        const float y1 = sp.screen_y + sp.screen_radius;
        if (x1 < 0.0F || x0 >= static_cast<float>(vw) || y1 < 0.0F ||
            y0 >= static_cast<float>(vh)) {
            continue;
        }
        const float min_x = std::clamp(x0, 0.0F, static_cast<float>(vw - 1U));
        const float max_x = std::clamp(x1, 0.0F, static_cast<float>(vw - 1U));
        const float min_y = std::clamp(y0, 0.0F, static_cast<float>(vh - 1U));
        const float max_y = std::clamp(y1, 0.0F, static_cast<float>(vh - 1U));
        const std::uint32_t tx0 = static_cast<std::uint32_t>(min_x) / ts;
        const std::uint32_t tx1 = std::min(static_cast<std::uint32_t>(max_x) / ts, tiles_x - 1U);
        const std::uint32_t ty0 = static_cast<std::uint32_t>(min_y) / ts;
        const std::uint32_t ty1 = std::min(static_cast<std::uint32_t>(max_y) / ts, tiles_y - 1U);
        for (std::uint32_t ty = ty0; ty <= ty1; ++ty) {
            for (std::uint32_t tx = tx0; tx <= tx1; ++tx) {
                ++res.tile_counts[static_cast<std::size_t>(ty) * static_cast<std::size_t>(tiles_x) +
                                  static_cast<std::size_t>(tx)];
            }
        }
    }
    return res;
}

std::array<float, 3> evaluate_ltc_area_light(const Vec3& shading_pos, const Vec3& shading_normal,
                                             float roughness,
                                             const LtcAreaLightDesc& light) noexcept {
    if (!is_finite_vec(shading_pos) || !is_finite_vec(shading_normal) ||
        !is_finite_vec(light.position) || !is_finite_vec(light.normal) ||
        !std::isfinite(light.half_width) || !std::isfinite(light.half_height) ||
        light.half_width <= 0.0F || light.half_height <= 0.0F) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double lpx = light.position.x;
    const double lpy = light.position.y;
    const double lpz = light.position.z;
    const double spx = shading_pos.x;
    const double spy = shading_pos.y;
    const double spz = shading_pos.z;
    const double lx = lpx - spx;
    const double ly = lpy - spy;
    const double lz = lpz - spz;
    const double dist = std::hypot(lx, std::hypot(ly, lz));
    if (!std::isfinite(dist) || dist <= 1.0e-4) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double dist_sq = dist * dist;
    if (!std::isfinite(dist_sq)) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double inv_d = 1.0 / dist;
    const double dir_x = lx * inv_d;
    const double dir_y = ly * inv_d;
    const double dir_z = lz * inv_d;

    const double snx = shading_normal.x;
    const double sny = shading_normal.y;
    const double snz = shading_normal.z;
    const double sn_len = std::hypot(snx, std::hypot(sny, snz));
    const double lnx = light.normal.x;
    const double lny = light.normal.y;
    const double lnz = light.normal.z;
    const double ln_len = std::hypot(lnx, std::hypot(lny, lnz));
    if (!std::isfinite(sn_len) || !std::isfinite(ln_len) || sn_len <= 1.0e-7 || ln_len <= 1.0e-7) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double ndotl = std::max(0.0, (dir_x * snx + dir_y * sny + dir_z * snz) / sn_len);
    const double ldot = std::max(0.0, ((-dir_x) * lnx + (-dir_y) * lny + (-dir_z) * lnz) / ln_len);
    if (!std::isfinite(ndotl) || !std::isfinite(ldot) || ndotl <= 0.0 || ldot <= 0.0) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double area =
        4.0 * static_cast<double>(light.half_width) * static_cast<double>(light.half_height);
    if (!std::isfinite(area) || area <= 0.0) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double denom = dist_sq + area * 0.25;
    if (!std::isfinite(denom) || denom <= 1.0e-12) {
        return {0.0F, 0.0F, 0.0F};
    }
    const double solid_angle = (area * ldot) / denom;
    const double rough =
        std::clamp(std::isfinite(roughness) ? static_cast<double>(roughness) : 0.5, 0.05, 1.0);
    const double ltc_scale = (ndotl * solid_angle) / (std::numbers::pi * (0.5 + 0.5 * rough));
    const double max_f = static_cast<double>(std::numeric_limits<float>::max());
    const auto safe_chan = [ltc_scale, max_f](float v) noexcept -> float {
        if (!std::isfinite(v) || v <= 0.0F) {
            return 0.0F;
        }
        const double out = ltc_scale * static_cast<double>(v);
        return std::isfinite(out) ? static_cast<float>(std::clamp(out, 0.0, max_f)) : 0.0F;
    };
    return {
        safe_chan(light.radiance[0]),
        safe_chan(light.radiance[1]),
        safe_chan(light.radiance[2]),
    };
}

std::array<float, 3> evaluate_hillaire_sky_transmittance(float altitude_km, float cos_zenith,
                                                         const AtmosphereParams& params) noexcept {
    const float top_km =
        (std::isfinite(params.atmosphere_radius_km) && std::isfinite(params.planet_radius_km))
            ? std::max(params.atmosphere_radius_km - params.planet_radius_km, 1.0F)
            : 100.0F;
    const float h = std::clamp(std::isfinite(altitude_km) ? altitude_km : 0.0F, 0.0F, top_km);
    const float mu = std::clamp(std::isfinite(cos_zenith) ? cos_zenith : 1.0F, -1.0F, 1.0F);
    if (mu < 0.0F) {
        return {0.0F, 0.0F, 0.0F};
    }
    const float hr =
        (std::isfinite(params.rayleigh_scale_height_km) && params.rayleigh_scale_height_km > 0.1F)
            ? params.rayleigh_scale_height_km
            : 8.0F;
    const float hm =
        (std::isfinite(params.mie_scale_height_km) && params.mie_scale_height_km > 0.05F)
            ? params.mie_scale_height_km
            : 1.2F;
    const float ms =
        std::clamp(std::isfinite(params.multi_scatter_factor) ? params.multi_scatter_factor : 0.25F,
                   0.0F, 1.0F);

    const float m = std::max(mu, 0.05F);
    const float airmass = 1.0F / (m + 0.15F * slash::exp(-3.885F * m));
    const float rho_r = slash::exp(-h / hr) * hr * airmass;
    const float rho_m = slash::exp(-h / hm) * hm * airmass;

    constexpr std::array<float, 3> kBetaRayleigh{5.802e-3F, 13.558e-3F, 33.1e-3F};
    constexpr float kBetaMie = 4.4e-3F;
    std::array<float, 3> trans{};
    for (std::size_t c = 0U; c < 3U; ++c) {
        const float tau = kBetaRayleigh[c] * rho_r + kBetaMie * rho_m;
        const float direct = slash::exp(-std::min(tau, 40.0F));
        const float scattered = direct * (1.0F + ms * 0.25F * (1.0F - direct));
        trans[c] = std::clamp(scattered, 0.0F, 1.0F);
    }
    return trans;
}

}
