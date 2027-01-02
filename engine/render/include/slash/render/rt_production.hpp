#pragma once

#include "slash/core/math.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace slash::render {

enum class BlasActionKind : std::uint8_t {
    None,
    Build,
    Refit,
    Compact,
};

struct BlasMeshDesc {
    std::uint64_t mesh_id = 0U;
    std::uint32_t vertex_count = 0U;
    std::uint32_t index_count = 0U;
    bool allow_update = false;
    bool allow_compaction = true;
    Vec3 bounds_min{};
    Vec3 bounds_max{};
};

struct BlasCommand {
    std::uint64_t mesh_id = 0U;
    BlasActionKind action = BlasActionKind::None;
    std::uint64_t estimated_bytes = 0U;
};

struct BlasFramePlan {
    std::vector<BlasCommand> builds;
    std::vector<BlasCommand> refits;
    std::vector<BlasCommand> compactions;
    std::uint32_t coalesced_barriers = 0U;
};

class RtBlasRefitManager {
public:
    void upsert_mesh(const BlasMeshDesc& desc);
    bool remove_mesh(std::uint64_t mesh_id);
    [[nodiscard]] BlasFramePlan plan_frame_updates(float refit_distortion_limit = 2.0F);
    [[nodiscard]] std::size_t mesh_count() const noexcept { return entries_.size(); }

private:
    struct Entry {
        BlasMeshDesc desc{};
        bool built = false;
        bool compacted = false;
        bool dirty_vertices = true;
        bool topology_changed = true;
        double built_volume = 0.0;
    };

    std::map<std::uint64_t, Entry> entries_;
};

[[nodiscard]] float compute_ray_differential_mip(float hit_distance, float ray_spread_angle_rad,
                                                 float surface_ndotv, float texels_per_meter,
                                                 std::uint32_t mip_count) noexcept;

struct RestirSample {
    std::uint32_t light_index = 0U;
    Vec3 position{};
    Vec3 radiance{};
    float target_pdf = 0.0F;
};

struct RestirReservoir {
    RestirSample sample{};
    float weight_sum = 0.0F;
    std::uint32_t sample_count = 0U;
    float final_weight = 0.0F;
};

class GpuRestirResampler {
public:
    static bool update_reservoir(RestirReservoir& r, const RestirSample& candidate, float weight,
                                 std::uint32_t& rng_state) noexcept;
    static void finalize_reservoir(RestirReservoir& r) noexcept;
    [[nodiscard]] static RestirReservoir combine_reservoirs(const RestirReservoir& current,
                                                            const RestirReservoir& neighbor,
                                                            float neighbor_target_pdf,
                                                            std::uint32_t max_confidence,
                                                            std::uint32_t& rng_state) noexcept;
};

struct SvgfPixelInput {
    std::array<float, 3> radiance{0.0F, 0.0F, 0.0F};
    Vec3 normal{0.0F, 1.0F, 0.0F};
    float depth = 1.0F;
    float motion_x = 0.0F;
    float motion_y = 0.0F;
};

struct SvgfHistoryPixel {
    std::array<float, 3> radiance{0.0F, 0.0F, 0.0F};
    float moment1 = 0.0F;
    float moment2 = 0.0F;
    float history_length = 0.0F;
    Vec3 normal{0.0F, 1.0F, 0.0F};
    float depth = 1.0F;
};

struct SvgfConfig {
    float temporal_alpha = 0.2F;
    float depth_reject_rel = 0.1F;
    float normal_reject_dot = 0.85F;
    float sigma_luma = 4.0F;
    float sigma_normal = 128.0F;
    float sigma_depth = 1.0F;
    std::uint32_t atrous_iterations = 3U;
};

class SvgfDenoiser {
public:
    explicit SvgfDenoiser(const SvgfConfig& config = {}) noexcept;

    [[nodiscard]] std::vector<std::array<float, 3>>
    denoise_frame(std::uint32_t width, std::uint32_t height,
                  const std::vector<SvgfPixelInput>& current,
                  std::vector<SvgfHistoryPixel>& history) const;

private:
    SvgfConfig config_{};
};

}
