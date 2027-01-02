#pragma once

#include "slash/core/math.hpp"
#include "slash/core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace slash::scene3d {

struct HairStrandControl {
    std::vector<Vec3> positions;
    std::vector<Vec3> prev_positions;
    std::vector<float> rest_lengths;
    float root_radius = 0.0004F;
    float tip_radius = 0.0001F;
};

struct HairSimParams {
    Vec3 gravity{0.0F, -9.81F, 0.0F};
    Vec3 wind{0.0F, 0.0F, 0.0F};
    float damping = 0.96F;
    float stiffness = 0.85F;
    int constraint_iterations = 4;
};

struct MarschnerHairMaterial {
    std::array<float, 3> melanin_absorption{0.35F, 0.55F, 0.85F};
    float longitudinal_roughness = 0.25F;
    float azimuthal_roughness = 0.35F;
    float cuticle_shift_rad = -0.05F;
    float ior = 1.55F;
};

struct MarschnerEvalResult {
    std::array<float, 3> r_lobe{0.0F, 0.0F, 0.0F};
    std::array<float, 3> tt_lobe{0.0F, 0.0F, 0.0F};
    std::array<float, 3> trt_lobe{0.0F, 0.0F, 0.0F};
    std::array<float, 3> total{0.0F, 0.0F, 0.0F};
};

struct DeepOpacityLayer {
    float front_depth = 0.0F;
    std::array<float, 4> optical_depth{0.0F, 0.0F, 0.0F, 0.0F};
};

enum class HairLodMode : std::uint8_t { Strands, Cards, ProxyMesh };

struct HairLodDecision {
    HairLodMode mode = HairLodMode::Strands;
    float strand_keep_ratio = 1.0F;
    float width_scale = 1.0F;
};

struct GroomImportReport {
    std::string source_format;
    std::vector<HairStrandControl> strands;
    std::size_t total_vertices = 0U;
};

class GpuHairGroom {
public:
    void add_strand(const std::vector<Vec3>& points, float root_radius = 0.0004F,
                    float tip_radius = 0.0001F);
    [[nodiscard]] std::size_t strand_count() const noexcept { return strands_.size(); }
    [[nodiscard]] const std::vector<HairStrandControl>& strands() const noexcept {
        return strands_;
    }

    void simulate_step(float dt_seconds, const HairSimParams& params);

    [[nodiscard]] static MarschnerEvalResult
    evaluate_marschner(Vec3 tangent, Vec3 light_dir, Vec3 view_dir,
                       const MarschnerHairMaterial& material) noexcept;

    [[nodiscard]] static float evaluate_deep_opacity_shadow(const DeepOpacityLayer& layer,
                                                            float sample_depth,
                                                            float layer_thickness) noexcept;

    [[nodiscard]] static HairLodDecision select_lod(float camera_distance, float card_switch_dist,
                                                    float proxy_switch_dist) noexcept;

    [[nodiscard]] static Result<GroomImportReport>
    import_groom_curves(const std::string& format_tag,
                        const std::vector<std::vector<Vec3>>& curves);

private:
    std::vector<HairStrandControl> strands_;
};

struct GpuParticle3D {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
    float age = 0.0F;
    float lifetime = 1.0F;
    float size = 0.1F;
    std::uint32_t id = 0U;
    std::uint32_t sub_emitter_id = 0U;
    bool alive = true;
};

struct ParticleRibbonVertex {
    Vec3 position{0.0F, 0.0F, 0.0F};
    float u = 0.0F;
    float v = 0.0F;
};

struct PbfFluidParticle {
    Vec3 position{0.0F, 0.0F, 0.0F};
    Vec3 velocity{0.0F, 0.0F, 0.0F};
    float density = 1000.0F;
};

class GpuParticleFluidSystem {
public:
    void spawn(GpuParticle3D particle);
    [[nodiscard]] std::size_t alive_count() const noexcept;
    [[nodiscard]] const std::vector<GpuParticle3D>& particles() const noexcept {
        return particles_;
    }

    std::size_t step_particles(float dt_seconds, Vec3 gravity, std::uint32_t sub_spawn_count = 0U);

    [[nodiscard]] std::vector<std::uint32_t> radix_sort_back_to_front(Vec3 camera_pos) const;

    [[nodiscard]] static std::vector<ParticleRibbonVertex>
    build_ribbon_trail(const std::vector<Vec3>& trail_points, Vec3 camera_pos, float half_width);

    static void step_pbf_fluid(std::vector<PbfFluidParticle>& particles, float dt_seconds,
                               float smoothing_radius, float rest_density);

private:
    std::vector<GpuParticle3D> particles_;
    std::uint32_t next_id_ = 1U;
};

}
