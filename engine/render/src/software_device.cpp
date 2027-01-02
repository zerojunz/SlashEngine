
#include "checks.hpp"
#include "cluster_cull.hpp"
#include "cluster_shadow.hpp"
#include "compositor.hpp"
#include "cpu_particles.hpp"
#include "decal.hpp"
#include "forward_post.hpp"
#include "frame_generation.hpp"
#include "frame_graph.hpp"
#include "fsr2.hpp"
#include "fsr3.hpp"
#include "gpu_device.hpp"
#include "hzb.hpp"
#include "mesh_blend.hpp"
#include "mesh_cull.hpp"
#include "mesh_shading.hpp"
#include "path_trace.hpp"
#include "persistent_scene.hpp"
#include "post_shading.hpp"
#include "ray_shadows.hpp"
#include "reflection.hpp"
#include "restir.hpp"
#include "sdfgi.hpp"
#include "sky_shading.hpp"
#include "small_triangles.hpp"
#include "splats.hpp"
#include "ssao.hpp"
#include "ssr.hpp"
#include "subsurface.hpp"
#include "taa.hpp"
#include "visibility.hpp"
#include "volumetric_fog.hpp"
#include "yuv.hpp"

#include "slash/core/bits.hpp"
#include "slash/core/log.hpp"
#include "slash/render/denoiser.hpp"
#include "slash/render/device.hpp"
#include "slash/render/frame_generator.hpp"
#include "slash/render/image.hpp"
#include "slash/render/light.hpp"
#include "slash/render/material.hpp"
#include "slash/render/pipeline_order.hpp"
#include "slash/render/shader.hpp"
#include "slash/render/upscaler.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slash::render {

namespace {

using detail::check_pixels;
using detail::check_texture_desc;
using detail::check_texture_region;
using detail::check_vertices;

constexpr std::int64_t kSubpixel = 256;
constexpr std::size_t kSmallTriangleMaxSoftwarePixels = std::size_t{64U} * 1024U * 1024U;

using Float4 = std::array<float, 4>;

struct Texture {
    TextureDesc desc;
    std::vector<Image> mips;
    std::vector<detail::CubeImage> cubes;
    detail::FloatImage floats;
    std::uint64_t written = 0;

    [[nodiscard]] Image& image() { return mips.front(); }
    [[nodiscard]] const Image& image() const { return mips.front(); }
};

struct Batch {
    TextureId texture = TextureId::None;
    Material material;
    std::size_t first = 0;
    std::size_t count = 0;
};

struct ScreenVertex {
    std::int64_t x = 0;
    std::int64_t y = 0;
    std::array<double, 8> varying{};
};

struct SoftwareMesh {
    std::vector<Vertex3D> vertices;
    std::shared_ptr<const std::vector<Vertex3D>> shared_vertices;
    std::vector<std::uint32_t> indices;
    std::vector<detail::IndexRange> ranges;
    std::vector<float> lod_distances;
    detail::Bounds bounds;
    std::vector<Vertex3D> previous;
    bool moved = false;
    std::uint32_t tie_mesh = 0;
    std::vector<std::uint32_t> tri_ranks;

    [[nodiscard]] const std::vector<Vertex3D>& vertex_list() const {
        return shared_vertices ? *shared_vertices : vertices;
    }

    [[nodiscard]] std::span<const std::uint32_t> triangles(std::uint32_t lod) const {
        const detail::IndexRange range = ranges.at(lod);
        return std::span(indices).subspan(range.first, range.count);
    }
};

struct ShadowDoubleBounds {
    std::array<double, 3> low{};
    std::array<double, 3> high{};
};

struct SoftwareClusterMesh {
    std::shared_ptr<const std::vector<Vertex3D>> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint32_t> groups;
    std::vector<std::uint32_t> clusters;
    std::vector<std::uint32_t> feedback;
    std::uint32_t group_count = 0;
    std::uint32_t cluster_count = 0;
    detail::Bounds bounds;
    detail::Bounds base_bounds;
    ShadowDoubleBounds hierarchy_bounds;
    bool has_base_bounds = false;
    bool has_hierarchy_bounds = false;
    double max_extent = 0.0;
    std::uint64_t residency_revision = 0;

    [[nodiscard]] double clip_extent() const noexcept {
        double extent = max_extent;
        if (has_hierarchy_bounds) {
            for (std::size_t i = 0; i < 3; ++i) {
                extent = std::max({extent, std::abs(hierarchy_bounds.low.at(i)),
                                   std::abs(hierarchy_bounds.high.at(i))});
            }
        }
        return extent;
    }
};

float round_up_f32_shadow(double value) noexcept {
    auto f = static_cast<float>(value);
    if (std::isfinite(f) && static_cast<double>(f) < value) {
        f = std::nextafter(f, std::numeric_limits<float>::infinity());
    }
    return f;
}

ShadowDoubleBounds compute_cluster_hierarchy_bounds(const detail::Bounds& base_bounds,
                                                    bool has_base_bounds,
                                                    std::span<const std::uint32_t> groups,
                                                    std::span<const std::uint32_t> clusters,
                                                    bool& out_valid) noexcept {
    ShadowDoubleBounds result;
    bool valid = has_base_bounds;
    bool failed = false;
    if (has_base_bounds) {
        for (std::size_t i = 0; i < 3; ++i) {
            const auto lo = static_cast<double>(base_bounds.low.at(i));
            const auto hi = static_cast<double>(base_bounds.high.at(i));
            if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi) {
                failed = true;
                break;
            }
            result.low.at(i) = lo;
            result.high.at(i) = hi;
        }
    }
    const auto grow = [&](const std::array<float, 3>& p, float pad) noexcept {
        if (failed) {
            return;
        }
        const double r = std::max(static_cast<double>(pad), 0.0);
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]) ||
            !std::isfinite(r)) {
            failed = true;
            return;
        }
        std::array<double, 3> lo{};
        std::array<double, 3> hi{};
        for (std::size_t i = 0; i < 3; ++i) {
            const auto c = static_cast<double>(p.at(i));
            lo.at(i) = c - r;
            hi.at(i) = c + r;
            if (!std::isfinite(lo.at(i)) || !std::isfinite(hi.at(i))) {
                failed = true;
                return;
            }
        }
        for (std::size_t i = 0; i < 3; ++i) {
            if (!valid) {
                result.low.at(i) = lo.at(i);
                result.high.at(i) = hi.at(i);
            } else {
                result.low.at(i) = std::min(result.low.at(i), lo.at(i));
                result.high.at(i) = std::max(result.high.at(i), hi.at(i));
            }
        }
        valid = true;
    };
    if ((groups.size() % detail::kClusterGroupWords) != 0U ||
        (clusters.size() % detail::kClusterDescWords) != 0U) {
        out_valid = false;
        return result;
    }
    for (std::size_t at = 0; at < groups.size(); at += detail::kClusterGroupWords) {
        grow({slash::bit_cast<float>(groups[at + 0U]), slash::bit_cast<float>(groups[at + 1U]),
              slash::bit_cast<float>(groups[at + 2U])},
             slash::bit_cast<float>(groups[at + 3U]));
    }
    for (std::size_t at = 0; at < clusters.size(); at += detail::kClusterDescWords) {
        grow({slash::bit_cast<float>(clusters[at + 2U]), slash::bit_cast<float>(clusters[at + 3U]),
              slash::bit_cast<float>(clusters[at + 4U])},
             slash::bit_cast<float>(clusters[at + 5U]));
        grow({slash::bit_cast<float>(clusters[at + 6U]), slash::bit_cast<float>(clusters[at + 7U]),
              slash::bit_cast<float>(clusters[at + 8U])},
             0.0F);
    }
    out_valid = valid && !failed;
    return result;
}

bool bounds_within_extent(const ShadowDoubleBounds& bounds, double max_extent) noexcept {
    if (!(max_extent >= 0.0) || !std::isfinite(max_extent)) {
        return false;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const double lo = bounds.low.at(i);
        const double hi = bounds.high.at(i);
        if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi || std::abs(lo) > max_extent ||
            std::abs(hi) > max_extent) {
            return false;
        }
    }
    return true;
}

bool is_centered_shadow_projection(const Mat4& proj) noexcept {
    for (const float value : proj) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    if (proj[1] != 0.0F || proj[2] != 0.0F || proj[3] != 0.0F || proj[4] != 0.0F ||
        proj[6] != 0.0F || proj[7] != 0.0F || proj[8] != 0.0F || proj[9] != 0.0F ||
        proj[12] != 0.0F || proj[13] != 0.0F) {
        return false;
    }
    if (!(proj[0] > 0.0F) || !(proj[5] > 0.0F) || !(proj[10] > 0.0F) || !(proj[14] > 0.0F)) {
        return false;
    }
    const bool is_ortho = proj[11] == 0.0F && proj[15] == 1.0F;
    const bool is_persp = proj[11] == -1.0F && proj[15] == 0.0F;
    return is_ortho || is_persp;
}

bool compute_shadow_bias_clip_pad(const detail::ShadowPass& pass, const Mat4& model,
                                  const detail::ClusterShadowScale& scale, double max_extent,
                                  double& out_pad) noexcept {
    out_pad = 0.0;
    const float bias = pass.uniforms.options[0];
    if (!std::isfinite(bias) || bias < 0.0F) {
        return false;
    }
    if (bias == 0.0F) {
        return true;
    }
    if (scale.singular || !(scale.max_scale > 0.0F) || !std::isfinite(scale.max_scale) ||
        !(max_extent >= 0.0) || !std::isfinite(max_extent)) {
        return false;
    }
    const Mat4& proj = pass.uniforms.projection;
    if (!is_centered_shadow_projection(proj)) {
        return false;
    }
    const Mat4 vm = multiply(pass.uniforms.view, model);
    for (const float value : vm) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    const Mat4 clip = multiply(proj, vm);
    for (const float value : clip) {
        if (!std::isfinite(value)) {
            return false;
        }
    }
    constexpr auto kF32Eps = static_cast<double>(std::numeric_limits<float>::epsilon());
    constexpr auto kF32Min = static_cast<double>(std::numeric_limits<float>::min());
    std::array<double, 3> w_max{};
    for (std::size_t row = 0; row < 3; ++row) {
        const double linear = (std::abs(static_cast<double>(model.at(row))) +
                               std::abs(static_cast<double>(model.at(4 + row))) +
                               std::abs(static_cast<double>(model.at(8 + row)))) *
                              max_extent;
        const double trans = std::abs(static_cast<double>(model.at(12 + row)));
        const double sum = linear + trans;
        const double bound = (sum * 1.001) + (8.0 * kF32Eps * sum) + (4.0 * kF32Min);
        if (!std::isfinite(bound)) {
            return false;
        }
        w_max.at(row) = bound;
    }
    std::array<double, 3> v_max{};
    for (std::size_t row = 0; row < 3; ++row) {
        const double linear =
            (std::abs(static_cast<double>(pass.uniforms.view.at(row))) * w_max[0]) +
            (std::abs(static_cast<double>(pass.uniforms.view.at(4 + row))) * w_max[1]) +
            (std::abs(static_cast<double>(pass.uniforms.view.at(8 + row))) * w_max[2]);
        const double trans = std::abs(static_cast<double>(pass.uniforms.view.at(12 + row)));
        const double sum = linear + trans;
        const double bound = (sum * 1.001) + (8.0 * kF32Eps * sum) + (4.0 * kF32Min);
        if (!std::isfinite(bound)) {
            return false;
        }
        v_max.at(row) = bound;
    }
    const double dv0 = (4.0 * kF32Eps * v_max[0]) + (2.0 * kF32Min);
    const double dv1 = (4.0 * kF32Eps * v_max[1]) + (2.0 * kF32Min);
    const double dv2 = (4.0 * kF32Eps * v_max[2]) + (2.0 * kF32Min);
    const auto p0 = static_cast<double>(proj[0]);
    const auto p5 = static_cast<double>(proj[5]);
    const auto p10 = static_cast<double>(proj[10]);
    const auto p14 = static_cast<double>(proj[14]);
    const bool is_persp = proj[11] == -1.0F;
    const std::array<double, 4> row_err{
        (p0 * dv0) + (4.0 * kF32Eps * p0 * v_max[0]) + (2.0 * kF32Min),
        (p5 * dv1) + (4.0 * kF32Eps * p5 * v_max[1]) + (2.0 * kF32Min),
        (p10 * dv2) + (4.0 * kF32Eps * ((p10 * v_max[2]) + p14)) + (2.0 * kF32Min),
        is_persp ? (dv2 + (4.0 * kF32Eps * v_max[2]) + (2.0 * kF32Min)) : 0.0,
    };
    const auto row_of = [&](std::size_t row) {
        return std::array<double, 4>{
            static_cast<double>(clip.at(row)), static_cast<double>(clip.at(4 + row)),
            static_cast<double>(clip.at(8 + row)), static_cast<double>(clip.at(12 + row))};
    };
    struct Spec {
        std::size_t a;
        std::size_t b;
        double sign;
    };
    constexpr std::array<Spec, 5> kSpecs{{
        {.a = 3U, .b = 0U, .sign = -1.0},
        {.a = 3U, .b = 0U, .sign = 1.0},
        {.a = 3U, .b = 1U, .sign = -1.0},
        {.a = 3U, .b = 1U, .sign = 1.0},
        {.a = 2U, .b = 0U, .sign = 0.0},
    }};
    constexpr std::array<double, 4> kZero{};
    double worst_pad = 0.0;
    for (const Spec& spec : kSpecs) {
        const std::array<double, 4> a = row_of(spec.a);
        const std::array<double, 4> b = spec.sign != 0.0 ? row_of(spec.b) : kZero;
        const std::array<double, 4> pl{a[0] + (spec.sign * b[0]), a[1] + (spec.sign * b[1]),
                                       a[2] + (spec.sign * b[2]), a[3] + (spec.sign * b[3])};
        const double len = std::sqrt((pl[0] * pl[0]) + (pl[1] * pl[1]) + (pl[2] * pl[2]));
        const double dir_abs = (std::abs(a[0]) + std::abs(b[0])) +
                               (std::abs(a[1]) + std::abs(b[1])) +
                               (std::abs(a[2]) + std::abs(b[2]));
        if (!(len > 0.0) || !std::isfinite(len) || !std::isfinite(dir_abs) || dir_abs > 1e6 * len) {
            continue;
        }
        const double err = row_err.at(spec.a) + (spec.sign != 0.0 ? row_err.at(spec.b) : 0.0);
        const double pad = (err / len) * static_cast<double>(scale.max_scale) * 2.0;
        if (!std::isfinite(pad)) {
            return false;
        }
        worst_pad = std::max(worst_pad, pad);
    }
    out_pad = worst_pad;
    return true;
}

bool shadow_bounds_rejected(const ShadowDoubleBounds& bounds, double max_extent,
                            std::span<const std::array<float, 4>> planes) noexcept {
    if (!bounds_within_extent(bounds, max_extent) || planes.empty()) {
        return false;
    }
    constexpr double kF64Eps = std::numeric_limits<double>::epsilon();
    constexpr double kF64Min = std::numeric_limits<double>::min();
    return std::ranges::any_of(planes, [&bounds](const std::array<float, 4>& plane) {
        if (!std::isfinite(plane[0]) || !std::isfinite(plane[1]) || !std::isfinite(plane[2]) ||
            !std::isfinite(plane[3])) {
            return false;
        }
        const double px = plane[0] >= 0.0F ? bounds.high[0] : bounds.low[0];
        const double py = plane[1] >= 0.0F ? bounds.high[1] : bounds.low[1];
        const double pz = plane[2] >= 0.0F ? bounds.high[2] : bounds.low[2];
        const double t0 = static_cast<double>(plane[0]) * px;
        const double t1 = static_cast<double>(plane[1]) * py;
        const double t2 = static_cast<double>(plane[2]) * pz;
        const auto t3 = static_cast<double>(plane[3]);
        const double sum = ((t0 + t1) + t2) + t3;
        const double mag = std::abs(t0) + std::abs(t1) + std::abs(t2) + std::abs(t3);
        if (!std::isfinite(sum) || !std::isfinite(mag)) {
            return false;
        }
        return sum + (16.0 * kF64Eps * mag) + (4.0 * kF64Min) < 0.0;
    });
}

struct SoftwareShadowCache {
    std::unique_ptr<std::uint32_t[]> words;
    std::optional<detail::ClusterShadowCutKey> key;
    std::uint32_t count = 0;
    bool attempted = false;
    std::optional<detail::ClusterShadowScale> scale;
};

struct SoftwareShadowRange {
    const detail::ClusterShadowSelector& selector;
    const SoftwareShadowCache& cache;
    ClusterFixedParams clip{};
    bool clip_enabled = false;
};

struct SoftwareClusterJob {
    ClusterMeshId mesh = ClusterMeshId::None;
    Mat4 transform{};
    Mat4 previous{};
    Material3D material;
    ClusterDrawView view;
    std::uint32_t layers = 1;
    ShadowCasting shadows = ShadowCasting::On;
    std::uint64_t ordinal = 0;
    MeshId vis_mesh_id = MeshId::None;
    MeshId vis2_mesh_id = MeshId::None;
    bool has_vis_draw = false;
    bool vis_eligible = false;
    std::uint32_t vis_job_id = 0;
    detail::ClusterCullUniforms uniforms{};
    std::vector<std::uint32_t> scratch;
    std::vector<std::uint32_t> out_indices;
    std::uint32_t vis2_base = 0;
    std::uint64_t clusters_pending = 0;
    SoftwareShadowCache shadow_cache{};
};

struct DepthTie {
    bool valid = false;
    int layer = 0;
    std::uint32_t mesh = 0;
    float depth = 0.0F;
    std::uint64_t ordinal = 0;
    std::uint32_t primitive = 0;
};

bool tie_group_before(const DepthTie& a, const DepthTie& b) noexcept {
    if (a.layer != b.layer) {
        return a.layer < b.layer;
    }
    if (a.mesh != b.mesh) {
        return a.mesh < b.mesh;
    }
    if (a.depth != b.depth) {
        return a.depth < b.depth;
    }
    return a.ordinal < b.ordinal;
}

bool depth_tie_before(const DepthTie& a, const DepthTie& b) noexcept {
    if (!b.valid) {
        return false;
    }
    if (a.layer != b.layer) {
        return a.layer < b.layer;
    }
    if (a.mesh != b.mesh) {
        return a.mesh < b.mesh;
    }
    if (a.depth != b.depth) {
        return a.depth < b.depth;
    }
    if (a.ordinal != b.ordinal) {
        return a.ordinal < b.ordinal;
    }
    return a.primitive < b.primitive;
}

struct HzbHistory {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t levels = 0;
    std::array<std::uint32_t, detail::kHzbMaxLevels> offsets{};
    Mat4 prev_jittered_vp{};
    std::uint64_t origin_revision = 0;
    bool primed = false;
    std::vector<float> pyramid;
};

struct ClipVertex {
    Float4 clip{};
    std::array<float, 31> varying{};
};

constexpr std::size_t kShadowCornerCacheSize = 128U;
static_assert((kShadowCornerCacheSize & (kShadowCornerCacheSize - 1U)) == 0U);
constexpr std::size_t kShadowCornerCacheMask = kShadowCornerCacheSize - 1U;

struct ShadowCornerEntry {
    ClipVertex corner{};
    std::uint32_t vertex = 0U;
    std::uint32_t stamp = 0U;
};

struct ShadowPassScratch {
    std::array<ShadowCornerEntry, kShadowCornerCacheSize> corner_cache{};
    std::uint32_t cache_stamp = 0U;
};
constexpr std::size_t kMotionVaryings = 20;
constexpr std::size_t kObjectVaryings = 28;

constexpr float kGuardBand = 256.0F;

struct ShadedVertex {
    float x = 0.0F;
    float y = 0.0F;
    float u = 0.0F;
    float v = 0.0F;
    std::array<double, 4> color{};
};

struct SoftwareShader {
    ShaderType type = ShaderType::Canvas;
    std::optional<ShaderVm> vertex;
    ShaderVm fragment;
    std::optional<ShaderVm> light;
    bool normal_used = false;
    bool specular_used = false;
    std::uint8_t compositor_outputs = 1;
    bool compositor_compute = false;
};

std::int64_t edge(const ScreenVertex& a, const ScreenVertex& b, std::int64_t px, std::int64_t py) {
    return ((b.x - a.x) * (py - a.y)) - ((b.y - a.y) * (px - a.x));
}

bool top_left(const ScreenVertex& a, const ScreenVertex& b) {
    const std::int64_t dy = b.y - a.y;
    return dy < 0 || (dy == 0 && b.x > a.x);
}

float clamp01(float value) {
    return std::clamp(value, 0.0F, 1.0F);
}

std::uint8_t to_byte(float value) {
    return static_cast<std::uint8_t>(std::lround(clamp01(value) * 255.0F));
}

struct WorldTarget {
    Image* bytes = nullptr;
    detail::HdrImage* hdr = nullptr;

    [[nodiscard]] std::uint32_t width() const {
        if (bytes != nullptr) {
            return bytes->width;
        }
        return hdr != nullptr ? hdr->width : 0U;
    }
    [[nodiscard]] std::uint32_t height() const {
        if (bytes != nullptr) {
            return bytes->height;
        }
        return hdr != nullptr ? hdr->height : 0U;
    }
    [[nodiscard]] Float4 load(std::size_t pixel) const {
        Float4 color{};
        if (bytes == nullptr && hdr == nullptr) {
            return color;
        }
        for (std::size_t i = 0; i < 4; ++i) {
            color.at(i) = bytes != nullptr
                              ? static_cast<float>(bytes->pixels[(pixel * 4) + i]) / 255.0F
                              : hdr->pixels[(pixel * 4) + i];
        }
        return color;
    }
    void store(std::size_t pixel, const Float4& color) const {
        if (bytes == nullptr && hdr == nullptr) {
            return;
        }
        for (std::size_t i = 0; i < 4; ++i) {
            if (bytes != nullptr) {
                bytes->pixels[(pixel * 4) + i] = to_byte(color.at(i));
            } else {
                hdr->pixels[(pixel * 4) + i] = detail::round_half(color.at(i));
            }
        }
    }
};

struct SsrHistory {
    detail::SsrImage image;
    detail::SsrCamera camera;
    bool primed = false;
};

struct TaaHistory {
    std::uint64_t frames = 0;
    Mat4 view_projection{};
    detail::HdrImage color;
    std::vector<float> velocity;
    bool primed = false;
};

struct Fsr2State {
    detail::Fsr2History history;
    detail::Fsr3History history3;
    detail::Fsr2Clock clock;
    Mat4 view_projection{};
    std::array<float, 2> jitter{};
    std::array<std::uint32_t, 4> sizes{};
    bool fsr3 = false;
    std::string added;
    std::unique_ptr<TemporalUpscaler> temporal;
    std::vector<float> output;
};

struct FogState {
    detail::FogClock clock;
    std::vector<Float4> density;
};

struct PathState {
    std::uint64_t key = 0;
    std::uint32_t samples = 0;
    std::vector<float> sums;
};

struct MotionBlurState {
    Mat4 view_projection{};
    bool primed = false;
};

struct FrameGenerationState {
    std::uint64_t frames = 0;
    detail::FramePrepared prepared;
    bool prepared_now = false;
    Mat4 view_projection{};
    bool primed = false;
    std::uint64_t generated_from = 0;
    detail::FrameGenerationHistory history;
    std::string added;
    std::unique_ptr<FrameGenerator> generator;
    std::uint32_t kept_width = 0;
    std::uint32_t kept_height = 0;
    std::vector<float> kept_depth;
    std::vector<float> kept_motion;
    bool kept_now = false;
    Mat4 projection = detail::kNoCamera;
    Mat4 camera = detail::kNoCamera;
};

struct DenoiserState {
    std::string added;
    std::unique_ptr<Denoiser> denoiser;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool failed = false;
};

struct NoisyPass {
    std::vector<float>* values = nullptr;
    std::size_t stride = 0;
    std::size_t first = 0;
    std::size_t channels = 0;
};

struct Fsr2Camera {
    std::array<float, 2> jitter{};
    Mat4 previous{};
    std::vector<float>* velocity = nullptr;
};

Float4 blend(BlendMode mode, const Float4& src, const Float4& dst) {
    Float4 out{};
    const float sa = src[3];
    switch (mode) {
    case BlendMode::Mix:
        for (std::size_t i = 0; i < 3; ++i) {
            out.at(i) = (src.at(i) * sa) + (dst.at(i) * (1.0F - sa));
        }
        out[3] = sa + (dst[3] * (1.0F - sa));
        break;
    case BlendMode::Add:
        for (std::size_t i = 0; i < 3; ++i) {
            out.at(i) = (src.at(i) * sa) + dst.at(i);
        }
        out[3] = (sa * sa) + dst[3];
        break;
    case BlendMode::Sub:
        for (std::size_t i = 0; i < 3; ++i) {
            out.at(i) = dst.at(i) - (src.at(i) * sa);
        }
        out[3] = dst[3] - (sa * sa);
        break;
    case BlendMode::Mul:
        for (std::size_t i = 0; i < 4; ++i) {
            out.at(i) = src.at(i) * dst.at(i);
        }
        break;
    case BlendMode::PremulAlpha:
        for (std::size_t i = 0; i < 3; ++i) {
            out.at(i) = src.at(i) + (dst.at(i) * (1.0F - sa));
        }
        out[3] = sa + (dst[3] * (1.0F - sa));
        break;
    }
    return out;
}

class SoftwareDevice final : public RenderDevice {
public:
    using RenderDevice::draw;

    explicit SoftwareDevice(jobs::Pool* pool) : pool_(pool) {}

    [[nodiscard]] Backend backend() const override { return Backend::Software; }

    [[nodiscard]] bool supports(TextureFormat format) const override {
        return format == TextureFormat::Rgba8 || format == TextureFormat::Rgba16F ||
               format == TextureFormat::R8 || format == TextureFormat::R16;
    }

    Result<TextureId> create_texture(const TextureDesc& desc,
                                     std::span<const std::uint8_t> texels) override {
        if (auto checked = check_texture_desc(desc); !checked) {
            return checked.error();
        }
        if (auto checked = check_pixels(desc, texels, true); !checked) {
            return checked.error();
        }
        Texture texture{.desc = desc,
                        .mips = {Image{.width = desc.width, .height = desc.height, .pixels = {}}},
                        .cubes = {},
                        .floats = {}};
        if (desc.cubes > 0) {
            texture.cubes.assign(desc.cubes, empty_cube(desc.width));
        } else {
            auto decoded = decode_mips(desc, texels);
            if (!decoded) {
                return decoded.error();
            }
            texture.mips = std::move(decoded.value());
        }
        keep_floats(texture, texels);
        const auto id = static_cast<TextureId>(next_texture_++);
        textures_[id] = std::move(texture);
        if (desc.render_target) {
            ++render_target_count_;
            if (retired_exposure_) {
                if (retired_exposure_->width == desc.width &&
                    retired_exposure_->height == desc.height) {
                    exposure_histories_.emplace(id, *retired_exposure_);
                }
                retired_exposure_.reset();
            }
        }
        ++texture_epoch_;
        return id;
    }

    Result<void> update_texture(TextureId texture, std::span<const std::uint8_t> texels) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return detail::unknown_texture(texture);
        }
        const TextureDesc& desc = it->second.desc;
        if (auto checked = check_pixels(desc, texels, false); !checked) {
            return checked;
        }
        auto decoded = decode_mips(desc, texels);
        if (!decoded) {
            return decoded.error();
        }
        it->second.mips = std::move(decoded.value());
        keep_floats(it->second, texels);
        it->second.written = ++writes_;
        if (radiance_key_ && radiance_key_->texture == texture) {
            radiance_key_.reset();
        }
        return {};
    }

    Result<void> update_texture_region(TextureId texture, std::uint32_t x, std::uint32_t y,
                                       std::uint32_t width, std::uint32_t height,
                                       std::span<const std::uint8_t> texels) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return detail::unknown_texture(texture);
        }
        const TextureDesc& desc = it->second.desc;
        if (auto checked = check_texture_region(desc, x, y, width, height, texels); !checked) {
            return checked;
        }
        auto decoded = decode_mip_texels(desc.format, width, height, texels, desc.srgb);
        if (!decoded) {
            return decoded.error();
        }
        std::vector<std::uint8_t>& dst = it->second.mips.at(0).pixels;
        const std::vector<std::uint8_t>& src = decoded.value();
        const std::size_t dst_stride = std::size_t{desc.width} * 4;
        const std::size_t src_stride = std::size_t{width} * 4;
        for (std::uint32_t row = 0; row < height; ++row) {
            std::memcpy(dst.data() + ((std::size_t{y} + row) * dst_stride) + (std::size_t{x} * 4),
                        src.data() + (std::size_t{row} * src_stride), src_stride);
        }
        if (desc.format == TextureFormat::Rgba16F) {
            detail::FloatImage& floats = it->second.floats;
            for (std::uint32_t row = 0; row < height; ++row) {
                const std::size_t dst_base =
                    (((std::size_t{y} + row) * floats.width) + std::size_t{x}) * 4;
                const std::size_t src_base = std::size_t{row} * width * 8;
                for (std::size_t i = 0; i < std::size_t{width} * 4; ++i) {
                    const std::size_t at = src_base + (i * 2);
                    floats.rgba[dst_base + i] = half_to_float(
                        static_cast<std::uint16_t>(texels[at] | (texels[at + 1] << 8U)));
                }
            }
        }
        it->second.written = ++writes_;
        if (radiance_key_ && radiance_key_->texture == texture) {
            radiance_key_.reset();
        }
        return {};
    }

    Result<void> convert_yuv_to_rgba(const YuvUpload& yuv, TextureId target) override {
        if (in_frame_) {
            return detail::frame_in_progress("convert_yuv_to_rgba");
        }
        const auto it = textures_.find(target);
        if (it == textures_.end()) {
            return detail::unknown_texture(target);
        }
        if (auto checked = detail::check_yuv_upload(yuv, it->second.desc, target); !checked) {
            return checked;
        }
        detail::yuv_to_rgba_cpu(yuv, it->second.mips.at(0));
        it->second.written = ++writes_;
        if (radiance_key_ && radiance_key_->texture == target) {
            radiance_key_.reset();
        }
        return {};
    }

    Result<void> convert_yuv_to_sampled(const YuvUpload& yuv, TextureId target,
                                        std::optional<MipMode> mip_mode) override {
        if (in_frame_) {
            return detail::frame_in_progress("convert_yuv_to_sampled");
        }
        const auto it = textures_.find(target);
        if (it == textures_.end()) {
            return detail::unknown_texture(target);
        }
        if (auto checked = detail::check_yuv_upload(yuv, it->second.desc, target, false);
            !checked) {
            return checked;
        }
        auto chain = detail::yuv_to_sampled_cpu_chain(yuv, it->second.desc, false, mip_mode);
        if (!chain) {
            return chain.error();
        }
        return update_texture(target, chain.value());
    }

    static Result<std::vector<Image>> decode_mips(const TextureDesc& desc,
                                                  std::span<const std::uint8_t> texels) {
        const std::uint32_t levels = effective_mip_levels(desc);
        std::vector<Image> mips;
        mips.reserve(levels);
        if (texels.empty()) {
            for (std::uint32_t level = 0; level < levels; ++level) {
                const auto [w, h] = mip_size(desc.width, desc.height, level);
                std::vector<std::uint8_t> pixels(std::size_t{w} * h * 4);
                if (desc.format == TextureFormat::R8 || desc.format == TextureFormat::R16) {
                    for (std::size_t i = 0; i < std::size_t{w} * h; ++i) {
                        pixels[(i * 4) + 3] = 255;
                    }
                }
                mips.push_back(
                    Image{.width = w, .height = h, .pixels = std::move(pixels), .srgb = desc.srgb});
            }
            return mips;
        }
        std::size_t offset = 0;
        for (std::uint32_t level = 0; level < levels; ++level) {
            const auto [w, h] = mip_size(desc.width, desc.height, level);
            const std::size_t level_bytes = texture_mip_bytes(desc.format, w, h);
            auto pixels = decode_mip_texels(desc.format, w, h, texels.subspan(offset, level_bytes),
                                            desc.srgb);
            if (!pixels) {
                return pixels.error();
            }
            mips.push_back(Image{
                .width = w, .height = h, .pixels = std::move(pixels.value()), .srgb = desc.srgb});
            offset += level_bytes;
        }
        return mips;
    }

    static void keep_floats(Texture& texture, std::span<const std::uint8_t> texels) {
        if (texture.desc.format != TextureFormat::Rgba16F) {
            return;
        }
        detail::FloatImage& floats = texture.floats;
        floats.width = texture.desc.width;
        floats.height = texture.desc.height;
        floats.rgba.assign(std::size_t{floats.width} * floats.height * 4, 0.0F);
        if (texels.size() < floats.rgba.size() * 2) {
            return;
        }
        for (std::size_t i = 0; i < floats.rgba.size(); ++i) {
            floats.rgba[i] = half_to_float(
                static_cast<std::uint16_t>(texels[i * 2] | (texels[(i * 2) + 1] << 8U)));
        }
    }

    void destroy_texture(TextureId texture) override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return;
        }
        if (it->second.desc.render_target) {
            --render_target_count_;
        }
        if (in_frame_) {
            retired_[texture] = std::move(it->second);
        }
        textures_.erase(it);
        ++texture_epoch_;
        if (const auto found = exposure_histories_.find(texture);
            !in_frame_ && render_target_count_ == 0 && exposure_histories_.size() == 1 &&
            found != exposure_histories_.end()) {
            retired_exposure_ = found->second;
        }
        exposure_histories_.erase(texture);
        forget_ssr_history(texture);
        forget_taa_history(texture);
        forget(compositor_histories_, texture);
        forget(hzb_histories_, texture);
        forget(fsr2_states_, texture);
        forget(fog_states_, texture);
        forget(sdfgi_states_, texture);
        forget(restir_states_, texture);
        forget(path_states_, texture);
        forget(frame_generation_states_, texture);
        forget(motion_blur_states_, texture);
        forget(denoiser_states_, texture);
    }

    [[nodiscard]] bool ray_tracing() const override { return true; }
    [[nodiscard]] bool generates_frames() const override { return true; }
#ifdef SLASH_RENDER_TEST_HOOKS
    [[nodiscard]] const detail::FrameGraphReport& graph_report() const noexcept {
        return graph_report_;
    }
#endif

    [[nodiscard]] std::size_t hzb_history_count() const noexcept { return hzb_histories_.size(); }
    [[nodiscard]] std::uint32_t path_samples(TextureId target) const override {
        for (const auto& [id, state] : path_states_) {
            if (id == target) {
                return state.samples;
            }
        }
        return 0;
    }

    Result<ShaderId> create_shader(const CompiledShader& shader) override {
        if (auto checked = detail::check_compiled_shader(shader, Backend::Software); !checked) {
            return checked.error();
        }
        auto made = std::make_shared<SoftwareShader>();
        made->type = shader.type;
        made->normal_used = shader.normal_map_used;
        made->specular_used = shader.specular_used;
        made->compositor_outputs = shader.compositor_outputs;
        made->compositor_compute = shader.compositor_compute;
        const std::vector<std::uint32_t>& entry_words =
            shader.type == ShaderType::Compositor && shader.compositor_compute
                ? shader.cpu_compute
                : shader.cpu_fragment;
        auto fragment = ShaderVm::load(entry_words);
        if (!fragment) {
            return fragment.error();
        }
        made->fragment = std::move(fragment).value();
        if (!shader.cpu_vertex.empty()) {
            auto vertex = ShaderVm::load(shader.cpu_vertex);
            if (!vertex) {
                return vertex.error();
            }
            made->vertex = std::move(vertex).value();
        }
        if (shader.light_used) {
            auto light = ShaderVm::load(shader.cpu_light);
            if (!light) {
                return light.error();
            }
            made->light = std::move(light).value();
        }
        const auto id = static_cast<ShaderId>(next_shader_++);
        shaders_[id] = std::move(made);
        return id;
    }

    void destroy_shader(ShaderId shader) override {
        const auto it = shaders_.find(shader);
        if (it == shaders_.end()) {
            return;
        }
        if (in_frame_) {
            retired_shaders_[shader] = std::move(it->second);
        }
        shaders_.erase(it);
    }

    Result<ParticlesId> create_particles(std::uint32_t amount, std::uint32_t trail) override {
        return particles_.create(amount, trail);
    }

    void destroy_particles(ParticlesId particles) override { particles_.destroy(particles); }

    Result<void> process_particle_chain(std::span<const ParticleRun> chain) override {
        return particles_.process(chain);
    }

    Result<void> draw_particles(ParticlesId particles, TextureId texture, const ParticleDraw& look,
                                const Material& material) override {
        if (!in_frame_) {
            return detail::no_frame("draw_particles");
        }
        if (auto made = particles_.vertices(particles, look, vertices_.size(), particle_vertices_);
            !made) {
            return made;
        }
        if (texture != TextureId::None && !textures_.contains(texture)) {
            return detail::unknown_texture(texture);
        }
        if (texture != TextureId::None && texture == frame_.target) {
            return detail::target_in_use(texture);
        }
        if (auto checked = detail::check_material(
                material, frame_.target, [&](TextureId id) { return usable(id); },
                [&](ShaderId id) {
                    const auto found = shaders_.find(id);
                    return found != shaders_.end() && found->second->type == ShaderType::Canvas;
                });
            !checked) {
            return checked;
        }
        if (auto checked = check_vertices(particle_vertices_, vertices_.size()); !checked) {
            return checked;
        }
        if (auto checked = detail::check_lighting_textures(
                frame_.lighting, [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (particle_vertices_.empty()) {
            return {};
        }
        if (material.scissor) {
            if (const Texture* target = find(frame_.target); target != nullptr) {
                const auto clamped = detail::clamp_scissor(*material.scissor, target->desc.width,
                                                           target->desc.height);
                if (clamped[2] <= 0 || clamped[3] <= 0) {
                    return {};
                }
            }
        }
        break_batch_ = true;
        auto drawn = draw(texture, particle_vertices_, material);
        break_batch_ = true;
        return drawn;
    }

    Result<std::vector<Particle>> read_particles(ParticlesId particles) override {
        if (in_frame_) {
            return detail::frame_in_progress("read_particles");
        }
        return particles_.read(particles);
    }

    Result<MeshId> create_mesh(std::span<const Vertex3D> vertices,
                               std::span<const std::uint32_t> indices,
                               std::span<const std::span<const std::uint32_t>> lods,
                               std::span<const float> lod_distances) override {
        if (auto checked = detail::check_mesh(vertices, indices, lods, lod_distances); !checked) {
            return checked.error();
        }
        SoftwareMesh mesh{.vertices = {vertices.begin(), vertices.end()},
                          .shared_vertices = {},
                          .indices = {},
                          .ranges = {},
                          .lod_distances = {lod_distances.begin(), lod_distances.end()},
                          .bounds = detail::mesh_bounds(vertices),
                          .previous = {},
                          .moved = false,
                          .tie_mesh = 0,
                          .tri_ranks = {}};
        mesh.indices = detail::mesh_index_buffer(vertices.size(), indices, lods, mesh.ranges);
        const auto id = static_cast<MeshId>(next_mesh_++);
        meshes_[id] = std::move(mesh);
        return id;
    }

    Result<void> update_mesh(MeshId mesh, std::span<const Vertex3D> vertices) override {
        if (in_frame_) {
            return detail::frame_in_progress("update_mesh");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return detail::unknown_mesh(mesh);
        }
        if (auto checked = detail::check_mesh_update(vertices, it->second.vertices.size());
            !checked) {
            return checked;
        }
        SoftwareMesh& found = it->second;
        if (!found.moved) {
            found.previous = std::move(found.vertices);
            found.moved = true;
        }
        found.vertices.assign(vertices.begin(), vertices.end());
        found.bounds = detail::mesh_bounds(vertices);
        return {};
    }

    Result<void> update_mesh_indices(MeshId mesh, std::span<const std::uint32_t> indices) override {
        if (in_frame_) {
            return detail::frame_in_progress("update_mesh_indices");
        }
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return detail::unknown_mesh(mesh);
        }
        SoftwareMesh& found = it->second;
        if (auto checked = detail::check_mesh_indices(indices, found.vertices.size()); !checked) {
            return checked;
        }
        found.indices.assign(indices.begin(), indices.end());
        found.ranges = {{.first = 0, .count = static_cast<std::uint32_t>(indices.size())}};
        found.lod_distances.clear();
        return {};
    }

    void set_mesh_bounds(MeshId mesh, std::array<float, 3> low,
                         std::array<float, 3> high) override {
        if (const auto it = meshes_.find(mesh); it != meshes_.end()) {
            it->second.bounds = {.low = low, .high = high};
        }
    }

    void destroy_mesh(MeshId mesh) override {
        const auto it = meshes_.find(mesh);
        if (it == meshes_.end()) {
            return;
        }
        if (in_frame_) {
            retired_meshes_[mesh] = std::move(it->second);
        }
        meshes_.erase(it);
    }

    Result<MaterialId> create_material(const Material3D& material) override {
        if (in_frame_) {
            return detail::frame_in_progress("create_material");
        }
        if (auto checked = detail::check_material_3d(material, TextureId::None,
                                                     [&](TextureId id) { return usable(id); });
            !checked) {
            return checked.error();
        }
        if (material.shader != ShaderId::None) {
            const auto found = shaders_.find(material.shader);
            if (found == shaders_.end() || found->second->type != ShaderType::Spatial) {
                return detail::not_spatial_shader(material.shader);
            }
        }
        const auto id = static_cast<MaterialId>(next_material_++);
        detail::MeshSurfaceUniforms surface = detail::mesh_surface_uniforms(material, 0);
        detail::apply_mesh_srgb_flags(surface, material, [&](TextureId tex) {
            const auto found = textures_.find(tex);
            return found != textures_.end() && found->second.desc.srgb;
        });
        materials_[id] = StoredMaterial{.material = material,
                                        .surface = surface,
                                        .texture_epoch = texture_epoch_,
                                        .has_textures = detail::material_has_textures(material)};
        ++stats_.scene_material_uploads;
        return id;
    }

    Result<void> update_material(MaterialId id, const Material3D& material) override {
        if (in_frame_) {
            return detail::frame_in_progress("update_material");
        }
        const auto it = materials_.find(id);
        if (it == materials_.end()) {
            return detail::unknown_material(id);
        }
        if (auto checked = detail::check_material_3d(material, TextureId::None,
                                                     [&](TextureId tex) { return usable(tex); });
            !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = shaders_.find(material.shader);
            if (found == shaders_.end() || found->second->type != ShaderType::Spatial) {
                return detail::not_spatial_shader(material.shader);
            }
        }
        const bool uv_dirty = detail::material_uv_changed(it->second.material, material);
        detail::MeshSurfaceUniforms surface = detail::mesh_surface_uniforms(material, 0);
        detail::apply_mesh_srgb_flags(surface, material, [&](TextureId tex) {
            const auto found = textures_.find(tex);
            return found != textures_.end() && found->second.desc.srgb;
        });
        it->second = StoredMaterial{.material = material,
                                    .surface = surface,
                                    .texture_epoch = texture_epoch_,
                                    .has_textures = detail::material_has_textures(material)};
        ++stats_.scene_material_uploads;
        if (uv_dirty) {
            for (auto& [inst_id, inst] : instances_) {
                if (inst.material == id && inst.slot_count > 0U) {
                    inst.dirty_uv = true;
                }
            }
        }
        return {};
    }

    void destroy_material(MaterialId id) override { materials_.erase(id); }

    Result<MeshInstanceId> create_mesh_instance(const MeshInstanceDesc& desc) override {
        const std::array<Mat4, 1> transforms{desc.transform};
        std::span<const Mat4> previous{};
        if (desc.previous) {
            previous = {&*desc.previous, 1};
        }
        return create_mesh_instances({.mesh = desc.mesh,
                                      .material = desc.material,
                                      .transforms = transforms,
                                      .previous_transforms = previous,
                                      .layers = desc.layers,
                                      .shadows = desc.shadows,
                                      .lod = desc.lod,
                                      .lod_bias = desc.lod_bias});
    }

    Result<void> update_mesh_instance(MeshInstanceId id, const MeshInstanceDesc& desc) override {
        const std::array<Mat4, 1> transforms{desc.transform};
        std::span<const Mat4> previous{};
        if (desc.previous) {
            previous = {&*desc.previous, 1};
        }
        return update_mesh_instances(id, {.mesh = desc.mesh,
                                          .material = desc.material,
                                          .transforms = transforms,
                                          .previous_transforms = previous,
                                          .layers = desc.layers,
                                          .shadows = desc.shadows,
                                          .lod = desc.lod,
                                          .lod_bias = desc.lod_bias});
    }

    Result<MeshInstanceId> create_mesh_instances(const MultiMeshInstanceDesc& desc) override {
        if (in_frame_) {
            return detail::frame_in_progress("create_mesh_instances");
        }
        const auto mesh_it = meshes_.find(desc.mesh);
        if (mesh_it == meshes_.end()) {
            return detail::unknown_mesh(desc.mesh);
        }
        if (!materials_.contains(desc.material)) {
            return detail::unknown_material(desc.material);
        }
        if (auto checked = detail::check_lod(desc.lod, mesh_it->second.ranges.size() - 1);
            !checked) {
            return checked.error();
        }
        if (auto checked = detail::check_lod_bias(desc.lod_bias); !checked) {
            return checked.error();
        }
        if (auto checked =
                detail::check_transforms_and_previous(desc.transforms, desc.previous_transforms);
            !checked) {
            return checked.error();
        }
        const auto count = static_cast<std::uint32_t>(desc.transforms.size());
        const std::optional<std::uint32_t> base = persistent_slots_.allocate(count);
        if (!base) {
            return detail::instance_slots_overflow();
        }
        const auto id = static_cast<MeshInstanceId>(next_instance_++);
        PersistentInstance inst;
        inst.mesh = desc.mesh;
        inst.material = desc.material;
        inst.slot_base = *base;
        inst.slot_count = count;
        inst.layers = desc.layers;
        inst.shadows = desc.shadows;
        inst.lod = desc.lod;
        inst.lod_bias = desc.lod_bias;
        inst.transforms.assign(desc.transforms.begin(), desc.transforms.end());
        if (!desc.previous_transforms.empty()) {
            inst.previous.assign(desc.previous_transforms.begin(), desc.previous_transforms.end());
        } else {
            inst.previous.assign(desc.transforms.begin(), desc.transforms.end());
        }
        instances_[id] = std::move(inst);
        stats_.scene_instance_uploads += count;
        return id;
    }

    Result<void> update_mesh_instances(MeshInstanceId id,
                                       const MultiMeshInstanceDesc& desc) override {
        if (in_frame_) {
            return detail::frame_in_progress("update_mesh_instances");
        }
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return detail::unknown_mesh_instance(id);
        }
        const auto mesh_it = meshes_.find(desc.mesh);
        if (mesh_it == meshes_.end()) {
            return detail::unknown_mesh(desc.mesh);
        }
        if (!materials_.contains(desc.material)) {
            return detail::unknown_material(desc.material);
        }
        if (auto checked = detail::check_lod(desc.lod, mesh_it->second.ranges.size() - 1);
            !checked) {
            return checked;
        }
        if (auto checked = detail::check_lod_bias(desc.lod_bias); !checked) {
            return checked;
        }
        if (auto checked =
                detail::check_transforms_and_previous(desc.transforms, desc.previous_transforms);
            !checked) {
            return checked;
        }
        const auto count = static_cast<std::uint32_t>(desc.transforms.size());
        PersistentInstance& inst = it->second;
        if (count != inst.slot_count) {
            const std::optional<std::uint32_t> next_base =
                persistent_slots_.reallocate(inst.slot_base, inst.slot_count, count);
            if (!next_base) {
                return detail::instance_slots_overflow();
            }
            inst.slot_base = *next_base;
            inst.slot_count = count;
        }
        inst.mesh = desc.mesh;
        inst.material = desc.material;
        inst.layers = desc.layers;
        inst.shadows = desc.shadows;
        inst.lod = desc.lod;
        inst.lod_bias = desc.lod_bias;
        inst.transforms.assign(desc.transforms.begin(), desc.transforms.end());
        if (!desc.previous_transforms.empty()) {
            inst.previous.assign(desc.previous_transforms.begin(), desc.previous_transforms.end());
        } else {
            inst.previous.assign(desc.transforms.begin(), desc.transforms.end());
        }
        inst.dirty_uv = false;
        stats_.scene_instance_uploads += count;
        return {};
    }

    void destroy_mesh_instance(MeshInstanceId id) override {
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return;
        }
        persistent_slots_.free(it->second.slot_base, it->second.slot_count);
        instances_.erase(it);
    }

    Result<void> draw_mesh_instance(MeshInstanceId id, const MeshInstanceDraw& draw) override {
        if (!in_frame_) {
            return detail::no_frame("draw_mesh_instance");
        }
        if (!frame_.scene) {
            return detail::no_scene();
        }
        const auto it = instances_.find(id);
        if (it == instances_.end()) {
            return detail::unknown_mesh_instance(id);
        }
        PersistentInstance& inst = it->second;
        const auto mesh_it = meshes_.find(inst.mesh);
        if (mesh_it == meshes_.end()) {
            return detail::unknown_mesh(inst.mesh);
        }
        const auto mat_it = materials_.find(inst.material);
        if (mat_it == materials_.end()) {
            return detail::unknown_material(inst.material);
        }
        StoredMaterial& mat = mat_it->second;
        if (mat.has_textures &&
            (mat.texture_epoch != texture_epoch_ || frame_.target != TextureId::None)) {
            if (auto checked = detail::check_material_textures(
                    mat.material, frame_.target, [&](TextureId tex) { return usable(tex); });
                !checked) {
                return checked;
            }
            if (mat.texture_epoch != texture_epoch_) {
                mat.surface = detail::mesh_surface_uniforms(mat.material, 0);
                detail::apply_mesh_srgb_flags(mat.surface, mat.material, [&](TextureId tex) {
                    const auto found = textures_.find(tex);
                    return found != textures_.end() && found->second.desc.srgb;
                });
                mat.texture_epoch = texture_epoch_;
            }
        }
        const std::uint32_t lod = draw.lod.value_or(inst.lod);
        if (auto checked = detail::check_lod(lod, mesh_it->second.ranges.size() - 1); !checked) {
            return checked;
        }
        if (mat.material.shader != ShaderId::None) {
            const auto found = shaders_.find(mat.material.shader);
            if (found == shaders_.end() || found->second->type != ShaderType::Spatial) {
                return detail::not_spatial_shader(mat.material.shader);
            }
        }
        if (inst.dirty_uv) {
            stats_.scene_instance_uploads += inst.slot_count;
            inst.dirty_uv = false;
        }
        if (inst.slot_count == 0U) {
            return {};
        }
        const std::uint32_t layers = draw.layers.value_or(inst.layers);
        const ShadowCasting shadows = draw.shadows.value_or(inst.shadows);
        if (!frame_.scene.has_value()) {
            return detail::no_scene();
        }
        const Scene3D& scene = *frame_.scene;
        const LodView lod_view = make_lod_view(scene.camera, scene.projection,
                                               current_frame_width(), scene.mesh_lod_threshold);
        std::uint64_t triangles = 0;
        for (std::size_t i = 0; i < inst.transforms.size(); ++i) {
            const std::uint32_t picked = pick_mesh_lod(
                lod_view, inst.transforms[i], mesh_it->second.bounds.low,
                mesh_it->second.bounds.high, mesh_it->second.lod_distances, inst.lod_bias, lod,
                static_cast<std::uint32_t>(mesh_it->second.ranges.size()));
            mesh_draws_.push_back(
                {.mesh = inst.mesh,
                 .transform = inst.transforms[i],
                 .material = mat.material,
                 .layers = layers,
                 .shadows = shadows,
                 .previous = draw.ignore_previous ? inst.transforms[i] : inst.previous[i],
                 .lod = picked});
            mesh_draw_ordinals_.push_back(next_draw_ordinal_++);
            triangles += mesh_it->second.ranges[picked].count / 3;
        }
        ++stats_.draws;
        stats_.triangles += triangles;
        return {};
    }

    Result<ClusterMeshId> create_cluster_mesh(const ClusterMeshDesc& desc) override {
        if (in_frame_) {
            return detail::frame_in_progress("create_cluster_mesh");
        }
        if (auto checked = detail::validate_cluster_mesh_desc(desc); !checked) {
            return checked.error();
        }
        const detail::Bounds bounds = detail::resolve_cluster_mesh_bounds(desc);
        const std::array<float, 3> zero{};
        const bool has_base_bounds =
            !desc.vertices.empty() || desc.low != zero || desc.high != zero;
        std::vector<std::uint32_t> packed_groups = detail::pack_cluster_groups(desc.groups);
        std::vector<std::uint32_t> packed_clusters = detail::pack_cluster_descs(desc.clusters);
        bool has_hierarchy_bounds = false;
        const ShadowDoubleBounds hierarchy_bounds = compute_cluster_hierarchy_bounds(
            bounds, has_base_bounds, packed_groups, packed_clusters, has_hierarchy_bounds);
        const auto id = static_cast<ClusterMeshId>(next_cluster_mesh_++);
        cluster_meshes_[id] = SoftwareClusterMesh{
            .vertices =
                std::make_shared<std::vector<Vertex3D>>(desc.vertices.begin(), desc.vertices.end()),
            .indices = {desc.indices.begin(), desc.indices.end()},
            .groups = std::move(packed_groups),
            .clusters = std::move(packed_clusters),
            .feedback = std::vector<std::uint32_t>(desc.groups.size(), 0U),
            .group_count = static_cast<std::uint32_t>(desc.groups.size()),
            .cluster_count = static_cast<std::uint32_t>(desc.clusters.size()),
            .bounds = bounds,
            .base_bounds = bounds,
            .hierarchy_bounds = hierarchy_bounds,
            .has_base_bounds = has_base_bounds,
            .has_hierarchy_bounds = has_hierarchy_bounds,
            .max_extent = detail::cluster_mesh_max_extent(desc),
        };
        return id;
    }

    Result<void> update_cluster_mesh_pages(ClusterMeshId mesh,
                                           const ClusterMeshPageUpdate& update) override {
        if (in_frame_) {
            return detail::frame_in_progress("update_cluster_mesh_pages");
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        SoftwareClusterMesh& data = it->second;
        if (auto checked = detail::validate_cluster_mesh_page_update(
                data.group_count, data.cluster_count, data.clusters, update);
            !checked) {
            return checked;
        }
        auto next_vertices =
            std::make_shared<std::vector<Vertex3D>>(update.vertices.begin(), update.vertices.end());
        std::vector<std::uint32_t> next_indices(update.indices.begin(), update.indices.end());
        detail::apply_cluster_mesh_page_update(data.groups, data.clusters, update);
        data.vertices = std::move(next_vertices);
        data.indices = std::move(next_indices);
        data.feedback.assign(data.group_count, 0U);
        ++data.residency_revision;
        if (update.vertices.empty()) {
            data.bounds = data.base_bounds;
        } else {
            detail::Bounds bounds = detail::mesh_bounds(update.vertices);
            if (data.has_base_bounds) {
                for (std::size_t i = 0; i < 3; ++i) {
                    bounds.low.at(i) = std::min(bounds.low.at(i), data.base_bounds.low.at(i));
                    bounds.high.at(i) = std::max(bounds.high.at(i), data.base_bounds.high.at(i));
                }
            }
            data.bounds = bounds;
        }
        bool has_hierarchy_bounds = false;
        data.hierarchy_bounds = compute_cluster_hierarchy_bounds(
            data.bounds, data.has_base_bounds || !update.vertices.empty(), data.groups,
            data.clusters, has_hierarchy_bounds);
        data.has_hierarchy_bounds = has_hierarchy_bounds;
        return {};
    }

    Result<std::vector<std::uint32_t>> read_cluster_feedback(ClusterMeshId mesh) override {
        if (in_frame_) {
            return detail::frame_in_progress("read_cluster_feedback");
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        return it->second.feedback;
    }

    void destroy_cluster_mesh(ClusterMeshId mesh) override {
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return;
        }
        if (in_frame_) {
            retired_cluster_meshes_[mesh] = std::move(it->second);
        }
        cluster_meshes_.erase(it);
    }

    Result<void> draw_cluster_mesh(ClusterMeshId mesh, const Mat4& transform,
                                   const Material3D& material, const ClusterDrawView& view,
                                   std::uint32_t layers, ShadowCasting shadows,
                                   const std::optional<Mat4>& previous) override {
        if (!in_frame_) {
            return detail::no_frame("draw_cluster_mesh");
        }
        if (!frame_.scene.has_value()) {
            return detail::no_scene();
        }
        const auto it = cluster_meshes_.find(mesh);
        if (it == cluster_meshes_.end()) {
            return detail::unknown_cluster_mesh(mesh);
        }
        if (!std::ranges::all_of(transform, [](float value) { return std::isfinite(value); })) {
            return make_error(ErrorCode::InvalidArgument, "a mesh's transform is finite");
        }
        if (auto checked = detail::check_material_3d(material, frame_.target,
                                                     [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (auto checked = detail::check_previous_transform(previous); !checked) {
            return checked;
        }
        if (auto checked = detail::check_cluster_draw_view(view); !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = shaders_.find(material.shader);
            if (found == shaders_.end() || found->second->type != ShaderType::Spatial) {
                return detail::not_spatial_shader(material.shader);
            }
        }
        cluster_jobs_.push_back({.mesh = mesh,
                                 .transform = transform,
                                 .previous = previous.value_or(transform),
                                 .material = material,
                                 .view = view,
                                 .layers = layers,
                                 .shadows = shadows,
                                 .ordinal = next_draw_ordinal_++,
                                 .vis_mesh_id = MeshId::None,
                                 .vis2_mesh_id = MeshId::None,
                                 .has_vis_draw = false,
                                 .uniforms = {},
                                 .scratch = {},
                                 .out_indices = {},
                                 .vis2_base = 0,
                                 .clusters_pending = 0});
        return {};
    }

    Result<bool> begin_frame(const Frame& frame) override {
        if (in_frame_) {
            return detail::frame_in_progress("begin_frame");
        }
        const bool capture = frame.scene && frame.scene->capture;
        if (frame.target == TextureId::None && !capture) {
            return make_error(ErrorCode::InvalidArgument,
                              "the software device has no window; draw to a render-target "
                              "texture");
        }
        if (frame.scene) {
            if (auto checked = detail::check_scene(*frame.scene); !checked) {
                return checked.error();
            }
            if (auto checked = detail::check_post(
                    frame.scene->post, frame.target, [&](TextureId id) { return usable(id); },
                    [&](TextureId id) {
                        const TextureDesc& desc = textures_.at(id).desc;
                        return std::pair{desc.width, desc.height};
                    });
                !checked) {
                return checked.error();
            }
            if (auto checked =
                    detail::check_sky(*frame.scene, [&](TextureId id) { return usable(id); });
                !checked) {
                return checked.error();
            }
            if (auto checked = detail::check_reflections(*frame.scene,
                                                         [&](TextureId id) {
                                                             const auto found = textures_.find(id);
                                                             return found == textures_.end()
                                                                        ? 0U
                                                                        : found->second.desc.cubes;
                                                         });
                !checked) {
                return checked.error();
            }
            if (auto checked = detail::check_effects(
                    *frame.scene,
                    [&](ShaderId id) -> std::uint8_t {
                        const auto found = shaders_.find(id);
                        return (found != shaders_.end() &&
                                found->second->type == ShaderType::Compositor)
                                   ? found->second->compositor_outputs
                                   : std::uint8_t{0};
                    },
                    [&](TextureId id) { return usable(id); },
                    [&](ShaderId id) {
                        const auto found = shaders_.find(id);
                        return found != shaders_.end() &&
                               found->second->type == ShaderType::Spatial;
                    },
                    frame.target);
                !checked) {
                return checked.error();
            }
        }
        if (capture) {
            if (frame.target != TextureId::None) {
                return make_error(ErrorCode::InvalidArgument,
                                  "a capture frame draws into its atlas; its target is None");
            }
            frame_ = frame;
            Scene3D& scene = *frame_.scene;
            scene.method = RenderMethod::ForwardPlus;
            scene.ssao.enabled = false;
            scene.ssr.enabled = false;
            scene.reflections.probes.clear();
            scene.post = {};
            frame_.lighting = {};
            in_frame_ = true;
            vertices_.clear();
            batches_.clear();
            mesh_draws_.clear();
            mesh_draw_ordinals_.clear();
            cluster_jobs_.clear();
            frame_cluster_meshes_.clear();
            next_frame_cluster_mesh_ = kFrameClusterMeshBase;
            next_draw_ordinal_ = 0;
            return true;
        }
        const auto it = textures_.find(frame.target);
        if (it == textures_.end()) {
            return detail::unknown_texture(frame.target);
        }
        if (!it->second.desc.render_target) {
            return detail::not_a_render_target(frame.target);
        }
        if (auto checked = detail::check_lighting(
                frame.lighting, frame.target, [&](TextureId id) { return usable(id); },
                [&](TextureId id) {
                    const TextureDesc& desc = textures_.at(id).desc;
                    return std::pair{desc.width, desc.height};
                });
            !checked) {
            return checked.error();
        }
        if (!frame.scene || !detail::uses_ssr(*frame.scene) ||
            detail::ray_reflection(*frame.scene)) {
            forget_ssr_history(frame.target);
        }
        if (!frame.scene || !detail::uses_taa(*frame.scene)) {
            forget_taa_history(frame.target);
        }
        if (!frame.scene || (!frame.scene->sdfgi.enabled && !frame.scene->capture)) {
            forget(sdfgi_states_, frame.target);
        }
        if (!frame.scene || (!frame.scene->ray_tracing.many_lights && !frame.scene->capture)) {
            forget(restir_states_, frame.target);
        }
        if (!frame.scene || !detail::uses_fsr2(*frame.scene)) {
            forget(fsr2_states_, frame.target);
        }
        if (!frame.scene || !detail::uses_volumetric_fog(*frame.scene)) {
            forget(fog_states_, frame.target);
        }
        if (!frame.scene || frame.scene->path_trace) {
            forget(hzb_histories_, frame.target);
        }
        frame_ = frame;
        in_frame_ = true;
        vertices_.clear();
        batches_.clear();
        mesh_draws_.clear();
        mesh_draw_ordinals_.clear();
        cluster_jobs_.clear();
        frame_cluster_meshes_.clear();
        next_frame_cluster_mesh_ = kFrameClusterMeshBase;
        next_draw_ordinal_ = 0;
        return true;
    }

    Result<void> draw_mesh(MeshId mesh, const Mat4& transform, const Material3D& material,
                           std::uint32_t layers, ShadowCasting shadows,
                           const std::optional<Mat4>& previous, std::uint32_t lod,
                           float lod_bias) override {
        if (!in_frame_) {
            return detail::no_frame("draw_mesh");
        }
        const auto it = meshes_.find(mesh);
        if (auto checked = detail::check_mesh_draw(frame_.scene.has_value(), it != meshes_.end(),
                                                   mesh, transform, material, frame_.target,
                                                   [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (auto checked = detail::check_previous_transform(previous); !checked) {
            return checked;
        }
        if (auto checked = detail::check_lod(lod, it->second.ranges.size() - 1); !checked) {
            return checked;
        }
        if (auto checked = detail::check_lod_bias(lod_bias); !checked) {
            return checked;
        }
        if (material.shader != ShaderId::None) {
            const auto found = shaders_.find(material.shader);
            if (found == shaders_.end() || found->second->type != ShaderType::Spatial) {
                return detail::not_spatial_shader(material.shader);
            }
        }
        if (!frame_.scene.has_value()) {
            return detail::no_scene();
        }
        const Scene3D& scene = *frame_.scene;
        const LodView lod_view = make_lod_view(scene.camera, scene.projection,
                                               current_frame_width(), scene.mesh_lod_threshold);
        const std::uint32_t picked =
            pick_mesh_lod(lod_view, transform, it->second.bounds.low, it->second.bounds.high,
                          it->second.lod_distances, lod_bias, lod,
                          static_cast<std::uint32_t>(it->second.ranges.size()));
        mesh_draws_.push_back({.mesh = mesh,
                               .transform = transform,
                               .material = material,
                               .layers = layers,
                               .shadows = shadows,
                               .previous = previous.value_or(transform),
                               .lod = picked});
        mesh_draw_ordinals_.push_back(next_draw_ordinal_++);
        ++stats_.draws;
        stats_.triangles += it->second.ranges[picked].count / 3;
        return {};
    }

    Result<void> draw(TextureId texture, std::span<const Vertex2D> vertices,
                      const Material& material) override {
        if (!in_frame_) {
            return detail::no_frame("draw");
        }
        if (texture != TextureId::None && !textures_.contains(texture)) {
            return detail::unknown_texture(texture);
        }
        if (texture != TextureId::None && texture == frame_.target) {
            return detail::target_in_use(texture);
        }
        if (auto checked = detail::check_material(
                material, frame_.target, [&](TextureId id) { return usable(id); },
                [&](ShaderId id) {
                    const auto found = shaders_.find(id);
                    return found != shaders_.end() && found->second->type == ShaderType::Canvas;
                });
            !checked) {
            return checked;
        }
        if (auto checked = check_vertices(vertices, vertices_.size()); !checked) {
            return checked;
        }
        if (auto checked = detail::check_lighting_textures(
                frame_.lighting, [&](TextureId id) { return usable(id); });
            !checked) {
            return checked;
        }
        if (vertices.empty()) {
            return {};
        }
        if (material.scissor) {
            if (const Texture* target = find(frame_.target); target != nullptr) {
                const auto clamped = detail::clamp_scissor(*material.scissor, target->desc.width,
                                                           target->desc.height);
                if (clamped[2] <= 0 || clamped[3] <= 0) {
                    return {};
                }
            }
        }
        if (batches_.empty() || break_batch_ || batches_.back().texture != texture ||
            batches_.back().material != material) {
            batches_.push_back(
                {.texture = texture, .material = material, .first = vertices_.size(), .count = 0});
            ++stats_.draws;
            break_batch_ = false;
        }
        batches_.back().count += vertices.size();
        vertices_.insert(vertices_.end(), vertices.begin(), vertices.end());
        stats_.triangles += vertices.size() / 3;
        return {};
    }

    Result<void> end_frame() override {
        if (!in_frame_) {
            return detail::no_frame("end_frame");
        }
        in_frame_ = false;
        struct FrameCleanup {
            SoftwareDevice* self;
            ~FrameCleanup() {
                for (const auto& [id, texture] : self->retired_) {
                    (void)texture;
                    forget(self->hzb_histories_, id);
                    forget(self->path_states_, id);
                }
                self->retired_.clear();
                self->retired_shaders_.clear();
                self->retired_meshes_.clear();
                self->retired_cluster_meshes_.clear();
                self->frame_cluster_meshes_.clear();
                self->next_frame_cluster_mesh_ = kFrameClusterMeshBase;
                self->next_draw_ordinal_ = 0;
                self->mesh_draws_.clear();
                self->mesh_draw_ordinals_.clear();
                self->cluster_jobs_.clear();
                self->effects_frame_.reset();
            }
        };
        const FrameCleanup cleanup{this};
        graph_report_ = {};
        if (!frame_.scene) {
            forget(compositor_histories_, frame_.target);
            ++stats_.frames;
            Texture& drawn = *find(frame_.target);
            drawn.written = ++writes_;
            Image& target = drawn.image();
            clear_image(target, frame_.clear);
            draw_2d_batches(target);
            count_frame(target);
            return {};
        }
        const bool is_capture = frame_.scene->capture.has_value();
        const Result<void> scene_done = execute_scene_frame(*frame_.scene);
        if (!scene_done) {
            return scene_done.error();
        }
        if (is_capture) {
            return {};
        }
        ++stats_.frames;
        Texture& drawn = *find(frame_.target);
        drawn.written = ++writes_;
        Image& target = drawn.image();
        draw_2d_batches(target);
        count_frame(target);
        if (detail::uses_motion_vectors(*frame_.scene, frame_.target)) {
            for (const detail::MeshDraw& draw : mesh_draws_) {
                if (const auto found = meshes_.find(draw.mesh); found != meshes_.end()) {
                    found->second.moved = false;
                    found->second.previous.clear();
                }
            }
        }
        return {};
    }

    Result<void> generate_frame(TextureId target, TextureId into) override {
        if (in_frame_) {
            return detail::frame_in_progress("generate_frame");
        }
        for (const TextureId id : {target, into}) {
            const auto it = textures_.find(id);
            if (it == textures_.end()) {
                return detail::unknown_texture(id);
            }
            if (!it->second.desc.render_target) {
                return detail::not_a_render_target(id);
            }
        }
        if (into == target) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frame writes into another render target than target");
        }
        const Image& shown = textures_.at(target).image();
        Texture& made = textures_.at(into);
        if (made.image().width != shown.width || made.image().height != shown.height) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frame writes into a render target of target's size");
        }
        FrameGenerationState& state = frame_generation_state(target);
        if (state.prepared.width == 0) {
            state.prepared = still_frame(shown.width, shown.height, nullptr, nullptr);
        }
        const bool reset = state.frames == 0 || state.generated_from + 1 != state.frames;
        detail::run_frame_generation(shown.pixels, shown.width, shown.height, state.prepared, reset,
                                     state.history, made.image().pixels);
        state.generated_from = state.frames;
        made.written = ++writes_;
        return {};
    }

    Result<void> generate_frames(TextureId target, std::span<const TextureId> into,
                                 std::string_view generator) override {
        if (generator.empty()) {
            return RenderDevice::generate_frames(target, into, generator);
        }
        if (in_frame_) {
            return detail::frame_in_progress("generate_frames");
        }
        if (!textures_.contains(target)) {
            return detail::unknown_texture(target);
        }
        if (!textures_.at(target).desc.render_target) {
            return detail::not_a_render_target(target);
        }
        const Image& shown = textures_.at(target).image();
        if (into.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "generate_frames writes into at least one render target");
        }
        for (const TextureId id : into) {
            const auto it = textures_.find(id);
            if (it == textures_.end()) {
                return detail::unknown_texture(id);
            }
            if (!it->second.desc.render_target) {
                return detail::not_a_render_target(id);
            }
            if (id == target) {
                return make_error(ErrorCode::InvalidArgument,
                                  "generate_frames writes into other render targets than target");
            }
            if (it->second.image().width != shown.width ||
                it->second.image().height != shown.height) {
                return make_error(ErrorCode::InvalidArgument,
                                  "generate_frames writes into render targets of target's size");
            }
        }
        const std::optional<FrameGeneratorInfo> info = find_frame_generator(generator);
        if (!info) {
            return make_error(ErrorCode::NotFound,
                              "no frame generator is named " + std::string(generator));
        }
        if (into.size() > info->max_frames) {
            return make_error(ErrorCode::InvalidArgument,
                              "frame generator " + info->name + " makes at most " +
                                  std::to_string(info->max_frames) + " frames between two");
        }
        FrameGenerationState* state = &frame_generation_state(target);
        bool fresh = false;
        if (state->added != generator) {
            state->generator = info->make();
            if (state->generator == nullptr) {
                state->added.clear();
                return make_error(ErrorCode::InvalidArgument,
                                  "frame generator " + info->name + " made nothing");
            }
            state->added = info->name;
            fresh = true;
        }
        const std::size_t pixels = std::size_t{shown.width} * shown.height;
        std::vector<float> color(pixels * 4);
        for (std::size_t i = 0; i < color.size(); ++i) {
            color[i] = static_cast<float>(shown.pixels[i]) / 255.0F;
        }
        std::vector<std::vector<float>> outputs(into.size(), std::vector<float>(pixels * 4, 0.0F));
        std::vector<NativeTexture> written;
        written.reserve(outputs.size());
        for (std::vector<float>& output : outputs) {
            written.push_back({.width = shown.width, .height = shown.height, .pixels = output});
        }
        const bool kept = state->kept_width != 0;
        const std::uint32_t render_width = kept ? state->kept_width : shown.width;
        const std::uint32_t render_height = kept ? state->kept_height : shown.height;
        const GeneratedFrames frames{
            .device = {.backend = Backend::Software},
            .commands = nullptr,
            .size = {.render_width = render_width,
                     .render_height = render_height,
                     .output_width = shown.width,
                     .output_height = shown.height},
            .color = {.width = shown.width, .height = shown.height, .pixels = color},
            .depth = state->kept_depth.empty() ? NativeTexture{}
                                               : NativeTexture{.width = state->kept_width,
                                                               .height = state->kept_height,
                                                               .pixels = state->kept_depth},
            .motion = state->kept_motion.empty() ? NativeTexture{}
                                                 : NativeTexture{.width = state->kept_width,
                                                                 .height = state->kept_height,
                                                                 .pixels = state->kept_motion},
            .outputs = written,
            .reset = fresh || state->frames == 0 || state->generated_from + 1 != state->frames,
            .projection = state->projection,
            .camera = state->camera};
        if (auto made = state->generator->generate(frames); !made) {
            return made;
        }
        for (std::size_t i = 0; i < into.size(); ++i) {
            Texture& made = textures_.at(into[i]);
            for (std::size_t p = 0; p < made.image().pixels.size(); ++p) {
                made.image().pixels[p] = to_byte(outputs[i][p]);
            }
            made.written = ++writes_;
        }
        state->generated_from = state->frames;
        return {};
    }

    Result<Image> read_texture(TextureId texture) override {
        if (in_frame_) {
            return detail::frame_in_progress("read_texture");
        }
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return detail::unknown_texture(texture);
        }
        if (!it->second.desc.render_target) {
            return detail::not_a_render_target(texture);
        }
        return it->second.image();
    }

    VsyncMode set_vsync(VsyncMode mode) override {
        vsync_ = mode;
        return vsync_;
    }
    [[nodiscard]] VsyncMode vsync() const override { return vsync_; }

    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t>
    texture_size(TextureId texture) const override {
        const auto it = textures_.find(texture);
        if (it == textures_.end()) {
            return {0, 0};
        }
        return {it->second.desc.width, it->second.desc.height};
    }

    [[nodiscard]] Stats stats() const override {
        Stats stats = stats_;
        stats.textures = static_cast<std::uint32_t>(textures_.size());
        for (const auto& [id, texture] : textures_) {
            if (texture.desc.format == TextureFormat::R8 ||
                texture.desc.format == TextureFormat::R16) {
                stats.texture_bytes += texture_bytes(texture.desc);
            } else {
                for (const Image& mip : texture.mips) {
                    stats.texture_bytes += mip.pixels.size();
                }
            }
        }
        stats.persistent_instances = persistent_slots_.live();
        for (const detail::FrameGraphReport::Pass& pass : graph_report_.passes) {
            ++(pass.culled ? stats.graph_culled : stats.graph_passes);
        }
        stats.graph_groups = graph_report_.groups;
        stats.transient_bytes = graph_report_.transient_bytes;
        stats.transient_allocated_bytes = graph_report_.allocated_bytes;
        return stats;
    }

private:
    struct Bound {
        const std::vector<Image>* mips = nullptr;
        Filter filter = Filter::Linear;
        bool repeat = false;
        bool srgb = false;
        std::uint8_t max_anisotropy = 1;

        [[nodiscard]] const Image* level0() const {
            return (mips != nullptr && !mips->empty()) ? &mips->front() : nullptr;
        }

        [[nodiscard]] Float4 sample_trilinear(float u, float v, float lod) const {
            const std::size_t last = mips->size() - 1U;
            const auto l0 = std::min(static_cast<std::size_t>(std::floor(lod)), last);
            const std::size_t l1 = std::min(l0 + 1U, last);
            const float frac = lod - static_cast<float>(l0);
            const Float4 c0 = sample_image((*mips)[l0], Filter::Linear, repeat, u, v, srgb);
            if (l0 == l1 || frac <= 0.0F) {
                return c0;
            }
            const Float4 c1 = sample_image((*mips)[l1], Filter::Linear, repeat, u, v, srgb);
            Float4 out{};
            for (std::size_t i = 0; i < 4; ++i) {
                out.at(i) = c0.at(i) + ((c1.at(i) - c0.at(i)) * frac);
            }
            return out;
        }

        [[nodiscard]] Float4 sample(float u, float v, float dudx = 0.0F, float dvdx = 0.0F,
                                    float dudy = 0.0F, float dvdy = 0.0F) const {
            if (mips == nullptr || mips->empty()) {
                return {1.0F, 1.0F, 1.0F, 1.0F};
            }
            if (mips->size() == 1U || !std::isfinite(dudx) || !std::isfinite(dvdx) ||
                !std::isfinite(dudy) || !std::isfinite(dvdy) ||
                (dudx == 0.0F && dvdx == 0.0F && dudy == 0.0F && dvdy == 0.0F)) {
                return sample_image((*mips)[0], filter, repeat, u, v, srgb);
            }
            const auto w = static_cast<float>((*mips)[0].width);
            const auto h = static_cast<float>((*mips)[0].height);
            const float len_x = std::hypot(dudx * w, dvdx * h);
            const float len_y = std::hypot(dudy * w, dvdy * h);
            const auto max_lod = static_cast<float>(mips->size() - 1U);
            if (filter == Filter::Nearest) {
                const float lod =
                    std::clamp(std::log2(std::max(std::max(len_x, len_y), 1.0e-8F)), 0.0F, max_lod);
                const auto level = static_cast<std::size_t>(
                    std::clamp(std::lround(lod), 0L, static_cast<long>(mips->size() - 1U)));
                return sample_image((*mips)[level], Filter::Nearest, repeat, u, v, srgb);
            }
            if (max_anisotropy > 1U) {
                const float major = std::max(len_x, len_y);
                const float minor = std::min(len_x, len_y);
                const float ratio =
                    std::min(major / std::max(minor, 1.0e-8F), static_cast<float>(max_anisotropy));
                const float lod =
                    std::clamp(std::log2(std::max(major / ratio, 1.0e-8F)), 0.0F, max_lod);
                const int taps = std::clamp(static_cast<int>(std::ceil(ratio)), 1,
                                            static_cast<int>(max_anisotropy));
                if (taps <= 1) {
                    return sample_trilinear(u, v, lod);
                }
                const float maj_u = len_x >= len_y ? dudx : dudy;
                const float maj_v = len_x >= len_y ? dvdx : dvdy;
                Float4 sum{};
                const float inv_taps = 1.0F / static_cast<float>(taps);
                for (int i = 0; i < taps; ++i) {
                    const float t = ((static_cast<float>(i) + 0.5F) * inv_taps) - 0.5F;
                    const Float4 tap = sample_trilinear(u + (maj_u * t), v + (maj_v * t), lod);
                    for (std::size_t c = 0; c < 4; ++c) {
                        sum.at(c) += tap.at(c);
                    }
                }
                for (std::size_t c = 0; c < 4; ++c) {
                    sum.at(c) *= inv_taps;
                }
                return sum;
            }
            const float lod =
                std::clamp(std::log2(std::max(std::max(len_x, len_y), 1.0e-8F)), 0.0F, max_lod);
            return sample_trilinear(u, v, lod);
        }
    };

    template <class States>
    static auto& state_for(States& states, TextureId target) {
        for (auto& [id, state] : states) {
            if (id == target) {
                return state;
            }
        }
        return states.emplace_back(target, typename States::value_type::second_type{}).second;
    }

    template <class States>
    static auto* find_state(States& states, TextureId target) {
        for (auto& [id, state] : states) {
            if (id == target) {
                return &state;
            }
        }
        return static_cast<typename States::value_type::second_type*>(nullptr);
    }

    template <class States>
    static const auto* find_state(const States& states, TextureId target) {
        for (const auto& [id, state] : states) {
            if (id == target) {
                return &state;
            }
        }
        return static_cast<const typename States::value_type::second_type*>(nullptr);
    }

    static void clear_image(Image& target, const Color& color) {
        const std::array<std::uint8_t, 4> clear = detail::to_rgba8(color);
        for (std::size_t i = 0; i < target.pixels.size(); i += 4) {
            std::copy(clear.begin(), clear.end(),
                      target.pixels.begin() + static_cast<std::ptrdiff_t>(i));
        }
    }

    void draw_2d_batches(Image& target) {
        const Mat4 view = frame_.view.value_or(
            pixel_projection(static_cast<float>(target.width), static_cast<float>(target.height)));
        for (const Batch& batch : batches_) {
            draw_batch(batch,
                       batch.material.transform ? multiply(view, *batch.material.transform) : view,
                       target);
        }
    }

    template <class States>
    static void forget(States& states, TextureId target) {
        std::erase_if(states, [&](const auto& entry) { return entry.first == target; });
    }

    template <std::size_t N>
    static ShaderVm::Textures textures_over(const std::array<Bound, N>* slots, std::size_t last) {
        const auto slot = [slots, last](std::uint32_t binding) -> const Bound& {
            return slots->at(std::min<std::size_t>(binding, last));
        };
        return ShaderVm::Textures{
            .sample = [slot](std::uint32_t binding, float u,
                             float v) { return slot(binding).sample(u, v); },
            .fetch = [slot](std::uint32_t binding, std::int32_t x, std::int32_t y) -> Float4 {
                const Image* image = slot(binding).level0();
                if (image == nullptr) {
                    return {1.0F, 1.0F, 1.0F, 1.0F};
                }
                if (x < 0 || y < 0 || std::cmp_greater_equal(x, image->width) ||
                    std::cmp_greater_equal(y, image->height)) {
                    return {0.0F, 0.0F, 0.0F, 0.0F};
                }
                const std::size_t at =
                    ((static_cast<std::size_t>(y) * image->width) + static_cast<std::size_t>(x)) *
                    4;
                const auto channel = [&](std::size_t i) {
                    return static_cast<float>(image->pixels[at + i]) / 255.0F;
                };
                return {channel(0), channel(1), channel(2), channel(3)};
            },
            .size = [slot](std::uint32_t binding) -> std::array<std::uint32_t, 2> {
                const Image* image = slot(binding).level0();
                if (image == nullptr) {
                    return {1, 1};
                }
                return {image->width, image->height};
            },
            .storage_size = {},
            .store = {}};
    }

    [[nodiscard]] detail::HdrImage cleared_world(std::uint32_t width, std::uint32_t height) const {
        detail::HdrImage world{.width = width, .height = height, .pixels = {}};
        world.pixels.resize(std::size_t{width} * height * 4);
        const Float4 clear_color = detail::forward_clear(frame_.clear);
        for (std::size_t i = 0; i < world.pixels.size(); i += 4) {
            std::copy(clear_color.begin(), clear_color.end(),
                      world.pixels.begin() + static_cast<std::ptrdiff_t>(i));
        }
        return world;
    }

    static std::size_t put_corner_varyings(ClipVertex& out, const detail::MeshCorner& corner) {
        std::size_t at = 0;
        const auto put = [&](std::span<const float> values) {
            for (const float value : values) {
                out.varying.at(at++) = value;
            }
        };
        put(corner.world);
        put(corner.normal);
        put(corner.tangent);
        put(corner.binormal);
        put(corner.uv);
        put(corner.color);
        put(corner.uv2);
        return at;
    }

    Texture* find(TextureId texture) {
        if (const auto it = textures_.find(texture); it != textures_.end()) {
            return &it->second;
        }
        if (const auto it = retired_.find(texture); it != retired_.end()) {
            return &it->second;
        }
        return nullptr;
    }

    [[nodiscard]] Bound bound(TextureId texture, bool repeat) {
        const Texture* found = texture == TextureId::None ? nullptr : find(texture);
        if (found == nullptr) {
            return {};
        }
        return {.mips = &found->mips,
                .filter = found->desc.filter,
                .repeat = repeat,
                .srgb = found->desc.srgb,
                .max_anisotropy = found->desc.max_anisotropy};
    }

    [[nodiscard]] bool texture_is_srgb(TextureId id) const {
        if (id == TextureId::None) {
            return false;
        }
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.srgb;
    }

    [[nodiscard]] detail::MeshSurfaceUniforms surface_uniforms(const Material3D& material,
                                                               std::uint32_t layers) const {
        detail::MeshSurfaceUniforms surface = detail::mesh_surface_uniforms(material, layers);
        detail::apply_mesh_srgb_flags(surface, material,
                                      [this](TextureId id) { return texture_is_srgb(id); });
        return surface;
    }

    void apply_path_srgb(detail::PathScene& paths, std::span<const detail::PathMesh> meshes) const {
        const std::size_t count = std::min(paths.draws.size(), meshes.size());
        for (std::size_t i = 0; i < count; ++i) {
            detail::apply_mesh_srgb_flags(paths.draws[i].surface, meshes[i].draw->material,
                                          [this](TextureId id) { return texture_is_srgb(id); });
        }
    }

    static ShadedVertex shaded(const Vertex2D& vertex) {
        constexpr double kByte = 255.0;
        return {.x = vertex.x,
                .y = vertex.y,
                .u = vertex.u,
                .v = vertex.v,
                .color = {vertex.rgba[0] / kByte, vertex.rgba[1] / kByte, vertex.rgba[2] / kByte,
                          vertex.rgba[3] / kByte}};
    }

    static std::optional<ScreenVertex> to_screen(const ShadedVertex& vertex, const Mat4& view,
                                                 const Image& target) {
        const float x = vertex.x;
        const float y = vertex.y;
        const float cx = (view[0] * x) + (view[4] * y) + view[12];
        const float cy = (view[1] * x) + (view[5] * y) + view[13];
        const float cw = (view[3] * x) + (view[7] * y) + view[15];
        if (!(cw > 0.0F)) {
            return std::nullopt;
        }
        const double sx = (static_cast<double>(cx / cw) + 1.0) * 0.5 * target.width;
        const double sy = (1.0 - static_cast<double>(cy / cw)) * 0.5 * target.height;
        constexpr double kLimit = 4.0e6;
        if (!(std::abs(sx) < kLimit) || !(std::abs(sy) < kLimit)) {
            return std::nullopt;
        }
        ScreenVertex out;
        out.x = std::llround(sx * kSubpixel);
        out.y = std::llround(sy * kSubpixel);
        out.varying = {
            vertex.u, vertex.v, vertex.color[0], vertex.color[1], vertex.color[2], vertex.color[3],
            x,        y};
        return out;
    }

    SoftwareShader* find_shader(ShaderId shader) const {
        if (const auto it = shaders_.find(shader); it != shaders_.end()) {
            return it->second.get();
        }
        if (const auto it = retired_shaders_.find(shader); it != retired_shaders_.end()) {
            return it->second.get();
        }
        return nullptr;
    }

    void draw_batch(const Batch& batch, const Mat4& view, Image& target) {
        const Material& material = batch.material;
        std::optional<std::array<std::int32_t, 4>> scissor;
        if (material.scissor) {
            const auto clamped =
                detail::clamp_scissor(*material.scissor, target.width, target.height);
            if (clamped[2] <= 0 || clamped[3] <= 0) {
                return;
            }
            scissor = clamped;
        }
        std::array<Bound, kMaterialTextureSlots> slots{};
        slots[0] = bound(batch.texture, false);
        for (std::size_t slot = 1; slot < kMaterialTextureSlots; ++slot) {
            const MaterialTexture& texture = material.textures.at(slot - 1);
            slots.at(slot) = bound(texture.texture, texture.repeat);
        }
        Shader shader{.material = &material,
                      .slots = slots,
                      .normal = bound(material.shading.normal_map, false),
                      .specular = bound(material.shading.specular_map, false),
                      .atlas = bound(frame_.lighting.atlas, false),
                      .shadows = bound(frame_.lighting.shadow_map, false),
                      .texel = {1.0F, 1.0F},
                      .game = nullptr,
                      .uniforms = {}};
        if (const Image* image = slots[0].level0(); image != nullptr) {
            shader.texel = {1.0F / static_cast<float>(image->width),
                            1.0F / static_cast<float>(image->height)};
        }
        std::vector<ShadedVertex> corners;
        corners.reserve(batch.count);
        for (std::size_t i = batch.first; i < batch.first + batch.count; ++i) {
            corners.push_back(shaded(vertices_[i]));
        }
        if (material.shader != ShaderId::None) {
            shader.game = find_shader(material.shader);
            const std::size_t constants =
                std::min(material.program.constants.size(), cpu_shader::kConstants);
            if (constants > 0) {
                std::memcpy(shader.uniforms.data(), material.program.constants.data(),
                            constants * sizeof(std::array<float, 4>));
            }
            const std::array<float, 4> texel{shader.texel[0], shader.texel[1], 0.0F, 0.0F};
            std::memcpy(shader.uniforms.data() + (cpu_shader::kConstants * sizeof(texel)),
                        texel.data(), sizeof(texel));
            if (shader.game != nullptr) {
                if (std::optional<ShaderVm>& vertex = shader.game->vertex; vertex.has_value()) {
                    run_vertex(*vertex, shader, corners);
                }
            }
        }
        for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
            const auto a = to_screen(corners[i], view, target);
            const auto b = to_screen(corners[i + 1], view, target);
            const auto c = to_screen(corners[i + 2], view, target);
            if (a && b && c) {
                rasterize(*a, *b, *c, shader, target, scissor);
            }
        }
    }

    struct Shader {
        const Material* material = nullptr;
        std::array<Bound, kMaterialTextureSlots> slots{};
        Bound normal;
        Bound specular;
        Bound atlas;
        Bound shadows;
        std::array<float, 2> texel{};
        SoftwareShader* game = nullptr;
        std::array<std::byte, cpu_shader::kUniformBytes> uniforms{};

        [[nodiscard]] ShaderVm::Textures textures() const { return textures_over(&slots, 3); }
    };

    static void run_vertex(ShaderVm& vm, const Shader& shader, std::vector<ShadedVertex>& corners) {
        const std::array<std::span<const std::byte>, 1> uniforms{shader.uniforms};
        const ShaderVm::Textures textures = shader.textures();
        for (std::size_t first = 0; first < corners.size(); first += ShaderVm::kLanes) {
            ShaderVm::Lanes lanes;
            lanes.count =
                static_cast<std::uint32_t>(std::min(ShaderVm::kLanes, corners.size() - first));
            for (std::size_t lane = 0; lane < lanes.count; ++lane) {
                const ShadedVertex& corner = corners[first + lane];
                auto& in = lanes.inputs.at(lane);
                in.at(cpu_shader::kVertex) = {corner.x, corner.y, 0.0F, 1.0F};
                in.at(cpu_shader::kUv) = {corner.u, corner.v, 0.0F, 0.0F};
                in.at(cpu_shader::kColor) = {
                    static_cast<float>(corner.color[0]), static_cast<float>(corner.color[1]),
                    static_cast<float>(corner.color[2]), static_cast<float>(corner.color[3])};
            }
            vm.run(lanes, uniforms, textures);
            for (std::size_t lane = 0; lane < lanes.count; ++lane) {
                const auto& out = lanes.outputs.at(lane);
                ShadedVertex& corner = corners[first + lane];
                corner.x = out.at(cpu_shader::kVertex)[0];
                corner.y = out.at(cpu_shader::kVertex)[1];
                corner.u = out.at(cpu_shader::kUv)[0];
                corner.v = out.at(cpu_shader::kUv)[1];
                for (std::size_t k = 0; k < 4; ++k) {
                    corner.color.at(k) = out.at(cpu_shader::kColor).at(k);
                }
            }
        }
    }

    struct Derivatives {
        std::array<float, 8> dx{};
        std::array<float, 8> dy{};
    };

    struct Triangle {
        ScreenVertex a;
        ScreenVertex b;
        ScreenVertex c;
        double area = 0.0;
        std::int64_t x0 = 0;
        std::int64_t y0 = 0;
        std::int64_t x1 = 0;
        std::int64_t y1 = 0;
        std::array<std::int64_t, 3> bias{};
        Derivatives slopes;

        bool at(std::int64_t px, std::int64_t py, std::array<float, 8>& varying,
                bool outside = false) const {
            const std::int64_t sx = (px * kSubpixel) + (kSubpixel / 2);
            const std::int64_t sy = (py * kSubpixel) + (kSubpixel / 2);
            const std::int64_t wa = edge(b, c, sx, sy);
            const std::int64_t wb = edge(c, a, sx, sy);
            const std::int64_t wc = edge(a, b, sx, sy);
            const bool inside = wa - bias[0] >= 0 && wb - bias[1] >= 0 && wc - bias[2] >= 0;
            if (!inside && !outside) {
                return false;
            }
            const double la = static_cast<double>(wa) / area;
            const double lb = static_cast<double>(wb) / area;
            const double lc = static_cast<double>(wc) / area;
            for (std::size_t k = 0; k < varying.size(); ++k) {
                varying.at(k) = static_cast<float>((la * a.varying.at(k)) + (lb * b.varying.at(k)) +
                                                   (lc * c.varying.at(k)));
            }
            return inside;
        }
    };

    static std::optional<Triangle>
    set_up(ScreenVertex a, ScreenVertex b, ScreenVertex c, const Image& target,
           const std::optional<std::array<std::int32_t, 4>>& scissor = std::nullopt) {
        std::int64_t area = edge(a, b, c.x, c.y);
        if (area == 0) {
            return std::nullopt;
        }
        if (area < 0) {
            std::swap(b, c);
            area = -area;
        }
        std::int64_t min_x = 0;
        std::int64_t min_y = 0;
        std::int64_t max_x = static_cast<std::int64_t>(target.width) - 1;
        std::int64_t max_y = static_cast<std::int64_t>(target.height) - 1;
        if (scissor) {
            min_x = std::max<std::int64_t>(min_x, (*scissor)[0]);
            min_y = std::max<std::int64_t>(min_y, (*scissor)[1]);
            max_x = std::min<std::int64_t>(max_x, static_cast<std::int64_t>((*scissor)[0]) +
                                                      (*scissor)[2] - 1);
            max_y = std::min<std::int64_t>(max_y, static_cast<std::int64_t>((*scissor)[1]) +
                                                      (*scissor)[3] - 1);
        }
        const auto first_pixel = [](std::int64_t lowest) {
            const std::int64_t shifted = lowest - (kSubpixel / 2);
            return shifted <= 0 ? -((-shifted) / kSubpixel)
                                : ((shifted + kSubpixel - 1) / kSubpixel);
        };
        Triangle out;
        out.x0 = std::max<std::int64_t>(min_x, first_pixel(std::min({a.x, b.x, c.x})));
        out.y0 = std::max<std::int64_t>(min_y, first_pixel(std::min({a.y, b.y, c.y})));
        out.x1 = std::min<std::int64_t>(max_x, first_pixel(std::max({a.x, b.x, c.x}) + 1) - 1);
        out.y1 = std::min<std::int64_t>(max_y, first_pixel(std::max({a.y, b.y, c.y}) + 1) - 1);
        if (out.x0 > out.x1 || out.y0 > out.y1) {
            return std::nullopt;
        }
        out.bias = {top_left(b, c) ? 0 : 1, top_left(c, a) ? 0 : 1, top_left(a, b) ? 0 : 1};

        const auto area_px = static_cast<double>(area) / static_cast<double>(kSubpixel);
        const std::array<double, 3> dx{static_cast<double>(b.y - c.y) / area_px,
                                       static_cast<double>(c.y - a.y) / area_px,
                                       static_cast<double>(a.y - b.y) / area_px};
        const std::array<double, 3> dy{static_cast<double>(c.x - b.x) / area_px,
                                       static_cast<double>(a.x - c.x) / area_px,
                                       static_cast<double>(b.x - a.x) / area_px};
        for (std::size_t k = 0; k < out.slopes.dx.size(); ++k) {
            out.slopes.dx.at(k) = static_cast<float>(
                (dx[0] * a.varying.at(k)) + (dx[1] * b.varying.at(k)) + (dx[2] * c.varying.at(k)));
            out.slopes.dy.at(k) = static_cast<float>(
                (dy[0] * a.varying.at(k)) + (dy[1] * b.varying.at(k)) + (dy[2] * c.varying.at(k)));
        }
        out.a = a;
        out.b = b;
        out.c = c;
        out.area = static_cast<double>(area);
        return out;
    }

    void rasterize(const ScreenVertex& a, const ScreenVertex& b, const ScreenVertex& c,
                   const Shader& shader, Image& target,
                   const std::optional<std::array<std::int32_t, 4>>& scissor = std::nullopt) {
        const auto triangle = set_up(a, b, c, target, scissor);
        if (!triangle) {
            return;
        }
        if (shader.game != nullptr) {
            rasterize_quads(*triangle, shader, target);
            return;
        }
        for (std::int64_t py = triangle->y0; py <= triangle->y1; ++py) {
            for (std::int64_t px = triangle->x0; px <= triangle->x1; ++px) {
                std::array<float, 8> varying{};
                if (!triangle->at(px, py, varying)) {
                    continue;
                }
                const Float4 color =
                    shade_pixel(shader, varying, triangle->slopes,
                                {static_cast<float>(px) + 0.5F, static_cast<float>(py) + 0.5F});
                write(shader, target, px, py, color);
            }
        }
    }

    void rasterize_quads(const Triangle& triangle, const Shader& shader, Image& target) {
        const Material& material = *shader.material;
        const std::array<std::span<const std::byte>, 1> uniforms{shader.uniforms};
        const ShaderVm::Textures textures = shader.textures();
        const bool normal_used =
            material.shading.normal_map != TextureId::None || shader.game->normal_used;
        const bool specular_used =
            material.shading.specular_map != TextureId::None || shader.game->specular_used;
        for (std::int64_t qy = triangle.y0 & ~std::int64_t{1}; qy <= triangle.y1; qy += 2) {
            for (std::int64_t qx = triangle.x0 & ~std::int64_t{1}; qx <= triangle.x1; qx += 2) {
                ShaderVm::Lanes lanes;
                lanes.count = 4;
                lanes.quad = true;
                std::array<bool, 4> covered{};
                std::array<std::array<float, 8>, 4> varyings{};
                for (std::size_t lane = 0; lane < 4; ++lane) {
                    const std::int64_t px = qx + static_cast<std::int64_t>(lane & 1U);
                    const std::int64_t py = qy + static_cast<std::int64_t>(lane >> 1U);
                    std::array<float, 8>& varying = varyings.at(lane);
                    covered.at(lane) = triangle.at(px, py, varying, true) && px >= triangle.x0 &&
                                       px <= triangle.x1 && py >= triangle.y0 && py <= triangle.y1;
                    const float u = varying[0];
                    const float v = varying[1];
                    Float4 normal{0.5F, 0.5F, 1.0F, 1.0F};
                    if (material.shading.normal_map != TextureId::None) {
                        normal =
                            shader.normal.sample(u, v, triangle.slopes.dx[0], triangle.slopes.dx[1],
                                                 triangle.slopes.dy[0], triangle.slopes.dy[1]);
                    }
                    Float4 shine =
                        shader.specular.sample(u, v, triangle.slopes.dx[0], triangle.slopes.dx[1],
                                               triangle.slopes.dy[0], triangle.slopes.dy[1]);
                    for (std::size_t i = 0; i < 4; ++i) {
                        shine.at(i) *= material.shading.specular.at(i);
                    }
                    auto& in = lanes.inputs.at(lane);
                    in.at(cpu_shader::kUv) = {u, v, 0.0F, 0.0F};
                    in.at(cpu_shader::kColor) = {varying[2], varying[3], varying[4], varying[5]};
                    in.at(cpu_shader::kFragCoord) = {static_cast<float>(px) + 0.5F,
                                                     static_cast<float>(py) + 0.5F, 0.0F, 1.0F};
                    in.at(cpu_shader::kTextureColor) =
                        shader.slots[0].sample(u, v, triangle.slopes.dx[0], triangle.slopes.dx[1],
                                               triangle.slopes.dy[0], triangle.slopes.dy[1]);
                    in.at(cpu_shader::kNormalTexel) = normal;
                    in.at(cpu_shader::kSpecular) = shine;
                }
                if (!covered[0] && !covered[1] && !covered[2] && !covered[3]) {
                    continue;
                }
                shader.game->fragment.run(lanes, uniforms, textures);
                for (std::size_t lane = 0; lane < 4; ++lane) {
                    if (!covered.at(lane) || lanes.discarded.at(lane)) {
                        continue;
                    }
                    const auto& out = lanes.outputs.at(lane);
                    std::optional<Float4> normal;
                    if (normal_used) {
                        normal = out.at(cpu_shader::kOutNormalMap);
                    }
                    std::optional<Float4> shine;
                    if (specular_used) {
                        shine = out.at(cpu_shader::kOutSpecular);
                    }
                    const Float4 color = light(shader, out.at(cpu_shader::kOutColor),
                                               varyings.at(lane), triangle.slopes, normal, shine);
                    write(shader, target, qx + static_cast<std::int64_t>(lane & 1U),
                          qy + static_cast<std::int64_t>(lane >> 1U), color);
                }
            }
        }
    }

    static void write(const Shader& shader, Image& target, std::int64_t px, std::int64_t py,
                      const Float4& color) {
        const std::size_t at =
            ((static_cast<std::size_t>(py) * target.width) + static_cast<std::size_t>(px)) * 4;
        Float4 dst{};
        for (std::size_t i = 0; i < 4; ++i) {
            dst.at(i) = static_cast<float>(target.pixels[at + i]) / 255.0F;
        }
        const Float4 src{clamp01(color[0]), clamp01(color[1]), clamp01(color[2]),
                         clamp01(color[3])};
        const Float4 out = blend(shader.material->blend, src, dst);
        for (std::size_t i = 0; i < 4; ++i) {
            target.pixels[at + i] = to_byte(out.at(i));
        }
    }

    [[nodiscard]] Float4 shade_pixel(const Shader& shader, const std::array<float, 8>& varying,
                                     const Derivatives& slopes,
                                     std::array<float, 2> frag_coord) const {
        const Material& material = *shader.material;
        const float u = varying[0];
        const float v = varying[1];
        const Float4 vertex_color{varying[2], varying[3], varying[4], varying[5]};
        Float4 color{};
        if (!material.program.code.empty()) {
            color = run_program(
                material.program,
                {.uv = {u, v},
                 .color = vertex_color,
                 .frag_coord = frag_coord,
                 .texel = shader.texel},
                [&](std::uint32_t slot, float su, float sv) {
                    return shader.slots.at(std::min<std::size_t>(slot, 3)).sample(su, sv);
                });
        } else {
            const Float4 sampled = shader.slots[0].sample(u, v, slopes.dx[0], slopes.dx[1],
                                                          slopes.dy[0], slopes.dy[1]);
            if (material.field.pixel_range > 0.0F) {
                const float across =
                    1.0F / std::max(std::abs(slopes.dx[0]) + std::abs(slopes.dy[0]), 1.0e-8F);
                const float down =
                    1.0F / std::max(std::abs(slopes.dx[1]) + std::abs(slopes.dy[1]), 1.0e-8F);
                const float scale = 0.5F * ((shader.texel[0] * across) + (shader.texel[1] * down));
                color = {vertex_color[0], vertex_color[1], vertex_color[2],
                         vertex_color[3] * distance_field_coverage(sampled, material.field, scale)};
            } else if (material.coverage) {
                color = {vertex_color[0], vertex_color[1], vertex_color[2],
                         vertex_color[3] * sampled[0]};
            } else {
                for (std::size_t i = 0; i < 4; ++i) {
                    color.at(i) = sampled.at(i) * vertex_color.at(i);
                }
            }
        }
        const Shading& shading = material.shading;
        if (shading.mode == LightMode::Unshaded) {
            return color;
        }
        std::optional<Float4> normal;
        if (shading.normal_map != TextureId::None) {
            normal =
                shader.normal.sample(u, v, slopes.dx[0], slopes.dx[1], slopes.dy[0], slopes.dy[1]);
        }
        std::optional<Float4> shine;
        if (shading.specular_map != TextureId::None) {
            shine = shader.specular.sample(u, v, slopes.dx[0], slopes.dx[1], slopes.dy[0],
                                           slopes.dy[1]);
            for (std::size_t i = 0; i < 4; ++i) {
                shine->at(i) *= shading.specular.at(i);
            }
        }
        return light(shader, color, varying, slopes, normal, shine);
    }

    [[nodiscard]] Float4 light(const Shader& shader, const Float4& color,
                               const std::array<float, 8>& varying, const Derivatives& slopes,
                               const std::optional<Float4>& normal_texel,
                               const std::optional<Float4>& shine) const {
        const Shading& shading = shader.material->shading;
        if (shading.mode == LightMode::Unshaded) {
            return color;
        }
        std::array<float, 2> position{varying[6], varying[7]};
        std::array<float, 2> position_dx{slopes.dx[6], slopes.dx[7]};
        std::array<float, 2> position_dy{slopes.dy[6], slopes.dy[7]};
        if (shading.to_lights) {
            const auto& m = *shading.to_lights;
            const auto linear = [&](std::array<float, 2> d) {
                return std::array{(m[0] * d[0]) + (m[1] * d[1]), (m[3] * d[0]) + (m[4] * d[1])};
            };
            position = linear(position);
            position[0] += m[2];
            position[1] += m[5];
            position_dx = linear(position_dx);
            position_dy = linear(position_dy);
        }
        ShadePixel pixel{
            .position = position, .color = color, .normal = std::nullopt, .specular = shine};
        if (normal_texel) {
            std::array<float, 2> u_axis{1.0F, 0.0F};
            std::array<float, 2> v_axis{0.0F, 1.0F};
            const float det = (slopes.dx[0] * slopes.dy[1]) - (slopes.dy[0] * slopes.dx[1]);
            if (std::abs(det) > 1.0e-12F) {
                const std::array<float, 2> along_u{
                    ((position_dx[0] * slopes.dy[1]) - (position_dy[0] * slopes.dx[1])) / det,
                    ((position_dx[1] * slopes.dy[1]) - (position_dy[1] * slopes.dx[1])) / det};
                const std::array<float, 2> along_v{
                    ((position_dy[0] * slopes.dx[0]) - (position_dx[0] * slopes.dy[0])) / det,
                    ((position_dy[1] * slopes.dx[0]) - (position_dx[1] * slopes.dy[0])) / det};
                const float lu = (along_u[0] * along_u[0]) + (along_u[1] * along_u[1]);
                const float lv = (along_v[0] * along_v[0]) + (along_v[1] * along_v[1]);
                if (lu > 0.0F && lv > 0.0F) {
                    const float su = std::sqrt(lu);
                    const float sv = std::sqrt(lv);
                    u_axis = {along_u[0] / su, along_u[1] / su};
                    v_axis = {along_v[0] / sv, along_v[1] / sv};
                }
            }
            pixel.normal = map_normal(*normal_texel, u_axis, v_axis);
        }
        const Image* shadow_image = shader.shadows.level0();
        return shade(
            frame_.lighting.lights, shading.ambient,
            {.mode = shading.mode,
             .light_mask = shading.light_mask,
             .z_index = shading.z_index,
             .layer = shading.layer},
            pixel, [&](float su, float sv) { return shader.atlas.sample(su, sv); },
            [&](std::uint32_t column, std::uint32_t row) -> std::array<std::uint8_t, 4> {
                if (shadow_image == nullptr || column >= shadow_image->width ||
                    row >= shadow_image->height) {
                    return kNoShadow;
                }
                const std::size_t at = ((std::size_t{row} * shadow_image->width) + column) * 4;
                return {shadow_image->pixels[at], shadow_image->pixels[at + 1],
                        shadow_image->pixels[at + 2], shadow_image->pixels[at + 3]};
            });
    }

    const SoftwareClusterMesh* find_cluster_mesh(ClusterMeshId mesh) const {
        if (const auto it = cluster_meshes_.find(mesh); it != cluster_meshes_.end()) {
            return &it->second;
        }
        if (const auto it = retired_cluster_meshes_.find(mesh);
            it != retired_cluster_meshes_.end()) {
            return &it->second;
        }
        return nullptr;
    }

    const SoftwareMesh& find_mesh(MeshId mesh) const {
        if (const auto it = meshes_.find(mesh); it != meshes_.end()) {
            return it->second;
        }
        if (const auto it = frame_cluster_meshes_.find(mesh); it != frame_cluster_meshes_.end()) {
            return it->second;
        }
        return retired_meshes_.at(mesh);
    }

    struct MeshShader {
        const Material3D* material = nullptr;
        detail::MeshSurfaceUniforms surface;
        const detail::MeshSceneUniforms* scene = nullptr;
        const detail::MeshMaps* maps = nullptr;
        std::array<Bound, detail::kMeshTextures> slots{};
        const detail::FloatImage* lightmap = nullptr;
        const Image* voxel_gi = nullptr;
        SoftwareShader* game = nullptr;
        SpatialUniforms game_uniforms{}; // NOLINT(readability-redundant-member-init)
    };

    struct MeshRaster {
        std::span<float> depth;
        std::uint32_t stride = 0;
        detail::AtlasRect viewport;
        CullMode cull = CullMode::Back;
        const MeshShader* game = nullptr;
        bool equal = false;
        bool depth_test = true;
        bool depth_write = true;
        DepthCompare depth_compare = DepthCompare::Less;
        float hash_scale = 0.0F;
        std::span<DepthTie> ties{}; // NOLINT(readability-redundant-member-init)
        DepthTie draw_tie{};        // NOLINT(readability-redundant-member-init)
    };

    struct MeshFragment {
        std::array<const ClipVertex*, 3> corners{};
        std::array<double, 3> shares{};
        double total = 0.0;
        bool front = true;
        std::optional<detail::GameSurface> game{}; // NOLINT(readability-redundant-member-init)
        float alpha_hash = 0.0F;
        std::array<float, 4> uv_deriv{};

        [[nodiscard]] float varying(std::size_t k) const {
            return static_cast<float>(((shares[0] * corners[0]->varying.at(k)) +
                                       (shares[1] * corners[1]->varying.at(k)) +
                                       (shares[2] * corners[2]->varying.at(k))) /
                                      total);
        }
        [[nodiscard]] std::array<float, 20> varyings() const {
            std::array<float, 20> out{};
            for (std::size_t k = 0; k < out.size(); ++k) {
                out.at(k) = varying(k);
            }
            return out;
        }
    };

    static detail::HdrImage depth_of_field(const Scene3D& scene, const detail::HdrImage& world,
                                           std::span<const float> depth,
                                           detail::PostSize depth_size) {
        const std::vector<detail::DofStep> plan =
            detail::dof_plan(scene.post, world.width, world.height);
        if (plan.empty()) {
            return world;
        }
        std::array<detail::HdrImage, 5> textures;
        const auto texture = [&](detail::DofTexture which) -> detail::HdrImage& {
            return textures.at(static_cast<std::size_t>(which) - 1);
        };
        for (const detail::DofStep& step : plan) {
            const detail::ForwardPostUniforms uniforms =
                detail::dof_uniforms(scene.post, step, scene.projection, depth_size);
            if (step.pass == detail::ForwardPass::DofSize) {
                detail::run_dof_size_pass(uniforms, world, depth, texture(step.target));
            } else if (step.pass == detail::ForwardPass::DofComposite) {
                detail::run_dof_composite_pass(uniforms, world, depth, texture(step.source),
                                               texture(step.target));
            } else {
                detail::run_dof_blur_pass(uniforms, texture(step.source), world,
                                          texture(step.target));
            }
        }
        return std::move(texture(detail::DofTexture::Out));
    }

    void draw_sky(const Scene3D& scene, const WorldTarget& target,
                  const std::array<float, 2>& jitter = {}) {
        if (!detail::sky_draws(scene)) {
            return;
        }
        const detail::SkyUniforms uniforms =
            detail::sky_uniforms(scene, target.width(), target.height(), jitter);
        const Texture* texture = nullptr;
        if (const TextureId id = detail::sky_texture(scene.sky); id != TextureId::None) {
            texture = find(id);
        }
        for (std::uint32_t y = 0; y < target.height(); ++y) {
            for (std::uint32_t x = 0; x < target.width(); ++x) {
                const float px = static_cast<float>(x) + 0.5F;
                const float py = static_cast<float>(y) + 0.5F;
                const detail::SkyRay ray = detail::sky_ray(uniforms, px, py);
                const Float4 texel = texture == nullptr
                                         ? Float4{1.0F, 1.0F, 1.0F, 1.0F}
                                         : sample_image(texture->image(), texture->desc.filter,
                                                        true, ray.coords[0], ray.coords[1]);
                target.store((std::size_t{y} * target.width()) + x,
                             detail::shade_sky(uniforms, ray, texel, px, py));
            }
        }
    }

    bool usable(TextureId id) const {
        const auto it = textures_.find(id);
        return it != textures_.end() && it->second.desc.cubes == 0;
    }

    static detail::CubeImage empty_cube(std::uint32_t size) {
        detail::CubeImage cube{.size = size, .levels = {}};
        for (std::uint32_t level = 0; level < detail::probe_levels(size); ++level) {
            const std::size_t n = size >> level;
            cube.levels.emplace_back(detail::kCubeFaces * n * n, Float4{0.0F, 0.0F, 0.0F, 1.0F});
        }
        return cube;
    }

    const detail::CubeImage* radiance(const Scene3D& scene) {
        if (!detail::radiance_used(scene)) {
            return nullptr;
        }
        const detail::RadianceKey key = detail::radiance_key(scene);
        if (!radiance_key_.has_value() || !(*radiance_key_ == key)) {
            const Texture* texture = key.texture != TextureId::None ? find(key.texture) : nullptr;
            radiance_ = detail::make_radiance(scene, [&](const std::array<float, 2>& coords) {
                return texture == nullptr ? Float4{1.0F, 1.0F, 1.0F, 1.0F}
                                          : sample_image(texture->image(), texture->desc.filter,
                                                         true, coords[0], coords[1]);
            });
            radiance_key_ = key;
        }
        return &radiance_;
    }

    struct CompositorHistoryEntry {
        std::array<std::vector<std::array<float, 4>>, 2> buffers{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
        std::uint8_t front = 0;
    };

    struct CompositorHistory {
        std::map<std::string, CompositorHistoryEntry, std::less<>> entries;
    };

    struct StagedHistoryEntry {
        std::array<std::vector<std::array<float, 4>>, 2> buffers{};
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        CompositorTextureFormat format = CompositorTextureFormat::Rgba16f;
        std::uint8_t front = 0;
        bool dirty = false;
        std::string name;
    };

    struct EffectsFrame {
        std::vector<std::array<std::uint32_t, 2>> texture_sizes;
        std::vector<detail::GraphResource> texture_resources;
        std::vector<bool> transient_storage;
        std::vector<bool> planned_written;
        std::vector<std::vector<std::array<float, 4>>> transient_slots;
        std::vector<bool> transient_written;
        std::vector<std::int32_t> texture_slots;
        std::vector<StagedHistoryEntry> history_entries;
        std::vector<bool> has_history;
        std::vector<std::vector<std::array<float, 4>>> screen_copies;
        std::vector<std::array<std::vector<std::array<float, 4>>, kMaxCompositorOutputs>>
            stage_buffers;
        std::vector<std::array<std::uint32_t, 2>> stage_sizes;
        const Scene3D* active_scene = nullptr;
        const WorldTarget* active_hdr = nullptr;
        Image* active_ldr = nullptr;
        std::uint32_t active_width = 0;
        std::uint32_t active_height = 0;
        std::span<const float> active_depth;
        std::span<float> active_depth_mut;
        std::span<const std::array<float, 4>> active_normals;
        bool active_has_depth = false;
        bool active_has_normals = false;
        const detail::MeshCameraUniforms* active_camera = nullptr;
        const detail::MeshSceneUniforms* active_lights = nullptr;
        const detail::MeshMaps* active_maps = nullptr;
        std::vector<ClipVertex>* active_corners = nullptr;
    };

    static StagedHistoryEntry make_staged_history_entry(const CompositorHistory* history,
                                                        const CompositorTextureDesc& desc,
                                                        std::uint32_t width, std::uint32_t height) {
        StagedHistoryEntry out;
        out.name = desc.name;
        if (history != nullptr) {
            if (const auto it = history->entries.find(desc.name); it != history->entries.end()) {
                const CompositorHistoryEntry& existing = it->second;
                if (existing.width == width && existing.height == height &&
                    existing.format == desc.format) {
                    out.buffers = existing.buffers;
                    out.width = existing.width;
                    out.height = existing.height;
                    out.format = existing.format;
                    out.front = existing.front;
                    out.dirty = false;
                    return out;
                }
            }
        }
        const std::size_t pixels = std::size_t{width} * height;
        const std::array<float, 4> clear =
            detail::quantize_compositor_texel({0.0F, 0.0F, 0.0F, 0.0F}, desc.format);
        out.buffers[0].assign(pixels, clear);
        out.buffers[1].assign(pixels, clear);
        out.width = width;
        out.height = height;
        out.format = desc.format;
        out.front = 0;
        out.dirty = true;
        return out;
    }

    static constexpr std::uint32_t kGraphShapeWidthShift = 24U;
    static constexpr std::uint64_t kGraphShapeSizeMask = 0xFFFFFFU;

    enum class SwFormat : std::uint8_t {
        R8Unorm = 1,
        Rg8Unorm = 2,
        Rgba8Unorm = 3,
        R16Unorm = 4,
        R16Float = 5,
        Rg16Float = 6,
        Rgba16Float = 7,
        R32Float = 8,
        Rgba32Float = 9,
        Rgba8UnormSrgb = 10,
        D32Float = 200,
    };

    static constexpr std::uint64_t sw_format_bytes(SwFormat format) {
        switch (format) {
        case SwFormat::R8Unorm:
            return 1;
        case SwFormat::Rg8Unorm:
        case SwFormat::R16Unorm:
        case SwFormat::R16Float:
            return 2;
        case SwFormat::Rgba8Unorm:
        case SwFormat::Rgba8UnormSrgb:
        case SwFormat::Rg16Float:
        case SwFormat::R32Float:
        case SwFormat::D32Float:
            return 4;
        case SwFormat::Rgba16Float:
            return 8;
        case SwFormat::Rgba32Float:
            return 16;
        }
        return 4;
    }

    static constexpr SwFormat sw_texture_format(const TextureDesc& desc) {
        switch (desc.format) {
        case TextureFormat::Rgba16F:
            return SwFormat::Rgba16Float;
        case TextureFormat::R8:
            return SwFormat::R8Unorm;
        case TextureFormat::R16:
            return SwFormat::R16Unorm;
        case TextureFormat::Rgba8:
        case TextureFormat::Bc7:
        case TextureFormat::Astc4x4:
            break;
        }
        return desc.srgb ? SwFormat::Rgba8UnormSrgb : SwFormat::Rgba8Unorm;
    }

    static detail::GraphShape sw_color_shape(SwFormat format, detail::PostSize size,
                                             bool storage = false) {
        return detail::graph_texture_shape(
            static_cast<std::uint8_t>(format), size.width, size.height, sw_format_bytes(format),
            storage ? detail::GraphTextureUsage::Storage : detail::GraphTextureUsage::Color);
    }

    static detail::GraphShape sw_depth_shape(detail::PostSize size) {
        return detail::graph_texture_shape(static_cast<std::uint8_t>(SwFormat::D32Float),
                                           size.width, size.height, 4U,
                                           detail::GraphTextureUsage::Depth);
    }

    static SwFormat sw_ssao_format(std::uint32_t texture) {
        if (texture == detail::kSsaoFinal) {
            return SwFormat::Rgba16Float;
        }
        switch (detail::ssao_format(texture)) {
        case detail::SsaoFormat::R16F:
            return SwFormat::R16Float;
        case detail::SsaoFormat::RG8:
            return SwFormat::Rg8Unorm;
        case detail::SsaoFormat::R8:
            return SwFormat::R8Unorm;
        case detail::SsaoFormat::R32F:
            return SwFormat::R32Float;
        }
        return SwFormat::R32Float;
    }

    static SwFormat sw_ssr_format(std::uint32_t texture) {
        switch (detail::ssr_format(texture)) {
        case detail::SsrFormat::R32F:
            return SwFormat::R32Float;
        case detail::SsrFormat::RGBA8:
            return SwFormat::Rgba8Unorm;
        case detail::SsrFormat::RGBA16F:
            return SwFormat::Rgba16Float;
        case detail::SsrFormat::RGBA32F:
            return SwFormat::Rgba32Float;
        case detail::SsrFormat::R8:
            return SwFormat::R8Unorm;
        }
        return SwFormat::Rgba8Unorm;
    }

    static constexpr SwFormat sw_compositor_format(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
            return SwFormat::Rgba16Float;
        case CompositorTextureFormat::Rgba8:
            return SwFormat::Rgba8Unorm;
        case CompositorTextureFormat::R16f:
            return SwFormat::R16Float;
        case CompositorTextureFormat::R8:
            return SwFormat::R8Unorm;
        case CompositorTextureFormat::Rg16f:
            return SwFormat::Rg16Float;
        }
        return SwFormat::Rgba16Float;
    }

    static constexpr SwFormat sw_effect_screen_format(EffectCallback point, bool forward,
                                                      SwFormat frame_format) {
        if (point == EffectCallback::PostTonemap) {
            return frame_format;
        }
        return forward ? SwFormat::Rgba16Float : SwFormat::Rgba8Unorm;
    }

    bool is_compositor_compute(ShaderId shader) const {
        const auto it = shaders_.find(shader);
        return it != shaders_.end() && it->second->compositor_compute;
    }

    void prepare_effects_resources(detail::FrameGraph& graph, const Scene3D& scene,
                                   TextureId target_id, std::uint32_t scene_w,
                                   std::uint32_t scene_h, std::uint32_t output_w,
                                   std::uint32_t output_h) {
        auto frame = std::make_unique<EffectsFrame>();
        const std::size_t tex_count = scene.effect_textures.size();
        const std::size_t fx_count = scene.effects.size();
        frame->texture_sizes.resize(tex_count);
        frame->texture_resources.assign(tex_count,
                                        std::numeric_limits<detail::GraphResource>::max());
        frame->transient_storage.assign(tex_count, false);
        frame->planned_written.assign(tex_count, false);
        frame->texture_slots.assign(tex_count, -1);
        frame->history_entries.resize(tex_count);
        frame->has_history.assign(tex_count, false);
        frame->screen_copies.resize(fx_count);
        frame->stage_buffers.resize(fx_count);
        frame->stage_sizes.assign(fx_count, {0U, 0U});

        for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                continue;
            }
            const CompositorEffect3D& fx = scene.effects[step.index];
            if (!is_compositor_compute(fx.shader)) {
                continue;
            }
            for (std::uint32_t o = 0; o < fx.output_count; ++o) {
                const std::int32_t out = fx.outputs.at(o);
                if (out >= 0) {
                    const auto idx = static_cast<std::size_t>(out);
                    const CompositorTextureDesc& desc = scene.effect_textures.at(idx);
                    if (!desc.history && desc.format == CompositorTextureFormat::Rgba16f) {
                        frame->transient_storage[idx] = true;
                    }
                }
            }
        }

        const CompositorHistory* history = find_state(compositor_histories_, target_id);
        for (std::size_t i = 0; i < tex_count; ++i) {
            const CompositorTextureDesc& desc = scene.effect_textures[i];
            const std::array<std::uint32_t, 2> size =
                detail::compositor_texture_size(desc, scene_w, scene_h, output_w, output_h);
            frame->texture_sizes[i] = size;
            if (desc.history) {
                frame->texture_resources[i] = graph.import(desc.name);
                frame->history_entries[i] =
                    make_staged_history_entry(history, desc, size[0], size[1]);
                frame->has_history[i] = true;
            } else {
                const detail::GraphShape shape = sw_color_shape(
                    sw_compositor_format(desc.format), {.width = size[0], .height = size[1]},
                    frame->transient_storage[i]);
                frame->texture_resources[i] = graph.transient(desc.name, shape);
            }
        }
        effects_frame_ = std::move(frame);
    }

    void bind_effects_frame(const detail::FrameGraph& graph, const detail::CompiledGraph& compiled,
                            const Scene3D& scene) {
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const std::size_t tex_count = scene.effect_textures.size();
        fx.transient_slots.resize(compiled.allocations.size());
        fx.transient_written.assign(tex_count, false);
        for (std::size_t i = 0; i < tex_count; ++i) {
            if (scene.effect_textures[i].history) {
                continue;
            }
            const detail::GraphResource res = fx.texture_resources[i];
            if (!graph.is_transient(res)) {
                continue;
            }
            const std::uint32_t slot = compiled.slots[res];
            if (slot >= fx.transient_slots.size()) {
                continue;
            }
            fx.texture_slots[i] = static_cast<std::int32_t>(slot);
            if (fx.transient_slots[slot].empty()) {
                const std::uint64_t key = compiled.allocations[slot].key;
                const auto w = static_cast<std::uint32_t>((key >> kGraphShapeWidthShift) &
                                                          kGraphShapeSizeMask);
                const auto h = static_cast<std::uint32_t>(key & kGraphShapeSizeMask);
                fx.transient_slots[slot].assign(std::size_t{w} * h, {0.0F, 0.0F, 0.0F, 0.0F});
            }
        }
    }

    void commit_effects_histories(TextureId target_id, const Scene3D& scene) {
        if (!effects_frame_) {
            forget(compositor_histories_, target_id);
            return;
        }
        const bool any_history = std::ranges::any_of(
            scene.effect_textures, [](const CompositorTextureDesc& desc) { return desc.history; });
        if (!any_history) {
            forget(compositor_histories_, target_id);
            return;
        }
        CompositorHistory& history = state_for(compositor_histories_, target_id);
        std::erase_if(history.entries, [&](const auto& pair) {
            return std::ranges::none_of(scene.effect_textures,
                                        [&](const CompositorTextureDesc& desc) {
                                            return desc.history && desc.name == pair.first;
                                        });
        });
        EffectsFrame& fx = *effects_frame_;
        for (std::size_t i = 0; i < fx.has_history.size(); ++i) {
            if (!fx.has_history[i] || !fx.history_entries[i].dirty) {
                continue;
            }
            StagedHistoryEntry& staged = fx.history_entries[i];
            auto& dst = history.entries[staged.name];
            dst.buffers = std::move(staged.buffers);
            dst.width = staged.width;
            dst.height = staged.height;
            dst.format = staged.format;
            dst.front = staged.front;
        }
    }

    void run_effect_copy(std::size_t effect_index) {
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const std::size_t screen_pixels = std::size_t{fx.active_width} * fx.active_height;
        std::vector<std::array<float, 4>>& dst = fx.screen_copies.at(effect_index);
        dst.resize(screen_pixels);
        if (fx.active_hdr != nullptr) {
            for (std::size_t at = 0; at < screen_pixels; ++at) {
                dst[at] = fx.active_hdr->load(at);
            }
        } else if (fx.active_ldr != nullptr) {
            for (std::size_t at = 0; at < screen_pixels; ++at) {
                const std::size_t off = at * 4;
                for (std::size_t c = 0; c < 4; ++c) {
                    dst[at].at(c) = static_cast<float>(fx.active_ldr->pixels[off + c]) / 255.0F;
                }
            }
        }
    }

    void run_effect_pass(std::size_t effect_index, bool has_screen_copy,
                         std::uint32_t staged_mask) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        SoftwareShader* shader = find_shader(effect.shader);
        if (shader == nullptr) {
            return;
        }
        const std::uint32_t screen_w = fx.active_width;
        const std::uint32_t screen_h = fx.active_height;
        const std::size_t screen_pixels = std::size_t{screen_w} * screen_h;
        std::vector<std::array<float, 4>> local_screen;
        const std::vector<std::array<float, 4>>* screen_ptr = nullptr;
        if (has_screen_copy && fx.screen_copies.at(effect_index).size() == screen_pixels) {
            screen_ptr = &fx.screen_copies.at(effect_index);
        } else {
            local_screen.resize(screen_pixels);
            if (fx.active_hdr != nullptr) {
                for (std::size_t at = 0; at < screen_pixels; ++at) {
                    local_screen[at] = fx.active_hdr->load(at);
                }
            } else if (fx.active_ldr != nullptr) {
                for (std::size_t at = 0; at < screen_pixels; ++at) {
                    const std::size_t off = at * 4;
                    for (std::size_t c = 0; c < 4; ++c) {
                        local_screen[at].at(c) =
                            static_cast<float>(fx.active_ldr->pixels[off + c]) / 255.0F;
                    }
                }
            } else {
                return;
            }
            screen_ptr = &local_screen;
        }
        const std::vector<std::array<float, 4>>& screen = *screen_ptr;

        std::uint32_t target_w = screen_w;
        std::uint32_t target_h = screen_h;
        if (effect.outputs[0] >= 0) {
            const auto size = fx.texture_sizes.at(static_cast<std::size_t>(effect.outputs[0]));
            target_w = size[0];
            target_h = size[1];
        }
        fx.stage_sizes.at(effect_index) = {target_w, target_h};

        const bool read_normals = fx.active_has_depth && fx.active_has_normals &&
                                  effect.normal_roughness && !fx.active_normals.empty();
        const CompositorUniforms uniforms =
            detail::compositor_uniforms(scene, effect, screen_w, screen_h, read_normals,
                                        fx.active_has_depth, target_w, target_h);

        std::array<Bound, kCompositorTextures> params;
        for (std::size_t slot = 0; slot < params.size(); ++slot) {
            if (effect.named_textures.at(slot) < 0) {
                params.at(slot) = bound(effect.textures.at(slot), false);
            }
        }
        const auto sample_param = [&](std::uint32_t slot, float u,
                                      float v) -> std::array<float, 4> {
            const std::size_t idx_slot = std::min<std::size_t>(slot, params.size() - 1);
            const std::int32_t named = effect.named_textures.at(idx_slot);
            if (named >= 0) {
                const auto tex_idx = static_cast<std::size_t>(named);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                const auto size = fx.texture_sizes.at(tex_idx);
                const std::vector<std::array<float, 4>>* buf = nullptr;
                if (desc.history) {
                    if (fx.has_history[tex_idx]) {
                        const StagedHistoryEntry& entry = fx.history_entries.at(tex_idx);
                        buf = &entry.buffers.at(entry.front);
                    }
                } else {
                    const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                    if (alloc >= 0) {
                        buf = &fx.transient_slots.at(static_cast<std::size_t>(alloc));
                    }
                }
                if (buf == nullptr) {
                    return {0.0F, 0.0F, 0.0F, 0.0F};
                }
                return detail::sample_compositor_buffer(*buf, size[0], size[1], desc.filter, u, v);
            }
            return params.at(idx_slot).sample(u, v);
        };

        std::vector<std::array<float, 4>> out_screen;
        std::array<std::span<std::array<float, 4>>, kMaxCompositorOutputs> out_spans{};
        std::vector<std::size_t> flip_history;
        std::int32_t screen_out_slot = -1;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t out_target = effect.outputs.at(o);
            const bool staged = (staged_mask & (1U << o)) != 0U;
            if (staged) {
                auto& buf = fx.stage_buffers.at(effect_index).at(o);
                buf.assign(std::size_t{target_w} * target_h, {0.0F, 0.0F, 0.0F, 0.0F});
                if (out_target == kCompositorOutputScreen) {
                    if (target_w == screen_w && target_h == screen_h) {
                        buf = screen;
                    } else {
                        for (std::uint32_t y = 0; y < target_h; ++y) {
                            const float v = (static_cast<float>(y) + 0.5F) * uniforms.target[1];
                            for (std::uint32_t x = 0; x < target_w; ++x) {
                                const float u = (static_cast<float>(x) + 0.5F) * uniforms.target[0];
                                buf[(std::size_t{y} * target_w) + x] =
                                    detail::sample_compositor_buffer(
                                        screen, screen_w, screen_h, CompositorFilter::Linear, u, v);
                            }
                        }
                    }
                }
                out_spans.at(o) = buf;
                continue;
            }
            if (out_target == kCompositorOutputScreen) {
                if (target_w == screen_w && target_h == screen_h) {
                    out_screen = screen;
                } else {
                    out_screen.resize(std::size_t{target_w} * target_h);
                    for (std::uint32_t y = 0; y < target_h; ++y) {
                        const float v = (static_cast<float>(y) + 0.5F) * uniforms.target[1];
                        for (std::uint32_t x = 0; x < target_w; ++x) {
                            const float u = (static_cast<float>(x) + 0.5F) * uniforms.target[0];
                            out_screen[(std::size_t{y} * target_w) + x] =
                                detail::sample_compositor_buffer(screen, screen_w, screen_h,
                                                                 CompositorFilter::Linear, u, v);
                        }
                    }
                }
                out_spans.at(o) = out_screen;
                screen_out_slot = static_cast<std::int32_t>(o);
            } else {
                const auto tex_idx = static_cast<std::size_t>(out_target);
                const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                const std::array<float, 4> clear =
                    detail::quantize_compositor_texel({0.0F, 0.0F, 0.0F, 0.0F}, desc.format);
                if (desc.history) {
                    StagedHistoryEntry& entry = fx.history_entries.at(tex_idx);
                    const auto back = static_cast<std::uint8_t>(1U - entry.front);
                    out_spans.at(o) = entry.buffers.at(back);
                    flip_history.push_back(tex_idx);
                } else {
                    const std::int32_t alloc = fx.texture_slots.at(tex_idx);
                    out_spans.at(o) = fx.transient_slots.at(static_cast<std::size_t>(alloc));
                }
                std::ranges::fill(out_spans.at(o), clear);
            }
        }

        const detail::CompositorScreen comp_screen{
            .width = screen_w,
            .height = screen_h,
            .color = screen,
            .depth = fx.active_has_depth ? fx.active_depth : std::span<const float>{},
            .normal_roughness =
                read_normals ? fx.active_normals : std::span<const std::array<float, 4>>{}};
        const auto output_span = std::span(out_spans.data(), effect.output_count);
        if (shader->compositor_compute) {
            detail::run_compositor_compute(shader->fragment, uniforms, comp_screen, sample_param,
                                           target_w, target_h, output_span);
        } else {
            detail::run_compositor(shader->fragment, uniforms, comp_screen, sample_param, target_w,
                                   target_h, output_span);
        }

        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            if ((staged_mask & (1U << o)) != 0U) {
                continue;
            }
            const std::int32_t out_target = effect.outputs.at(o);
            if (out_target == kCompositorOutputScreen) {
                continue;
            }
            const auto tex_idx = static_cast<std::size_t>(out_target);
            const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
            const CompositorTextureFormat fmt = desc.format;
            for (std::array<float, 4>& pixel : out_spans.at(o)) {
                pixel = detail::quantize_compositor_texel(pixel, fmt);
            }
            if (!desc.history) {
                fx.transient_written[tex_idx] = true;
            }
        }
        for (const std::size_t tex_idx : flip_history) {
            StagedHistoryEntry& entry = fx.history_entries.at(tex_idx);
            entry.front = static_cast<std::uint8_t>(1U - entry.front);
            entry.dirty = true;
        }
        if (screen_out_slot >= 0) {
            store_effect_screen(fx, out_screen, target_w, target_h);
        }
    }

    static void store_effect_screen(EffectsFrame& fx,
                                    const std::vector<std::array<float, 4>>& pixels,
                                    std::uint32_t width, std::uint32_t height) {
        const std::size_t count = std::size_t{width} * height;
        if (fx.active_hdr != nullptr) {
            for (std::size_t at = 0; at < count && at < pixels.size(); ++at) {
                fx.active_hdr->store(at, pixels[at]);
            }
        } else if (fx.active_ldr != nullptr) {
            for (std::size_t at = 0; at < count && at < pixels.size(); ++at) {
                const std::size_t off = at * 4;
                for (std::size_t c = 0; c < 4; ++c) {
                    fx.active_ldr->pixels[off + c] = static_cast<std::uint8_t>(
                        std::lround(std::clamp(pixels[at].at(c), 0.0F, 1.0F) * 255.0F));
                }
            }
        }
    }

    void run_effect_stage_copy(std::size_t effect_index, std::uint32_t output_slot) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const CompositorEffect3D& effect = scene.effects.at(effect_index);
        const std::int32_t out_target = effect.outputs.at(output_slot);
        const std::vector<std::array<float, 4>>& staged =
            fx.stage_buffers.at(effect_index).at(output_slot);
        const auto [target_w, target_h] = fx.stage_sizes.at(effect_index);
        if (out_target == kCompositorOutputScreen) {
            store_effect_screen(fx, staged, target_w, target_h);
            return;
        }
        const auto tex_idx = static_cast<std::size_t>(out_target);
        const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
        std::vector<std::array<float, 4>>* dst = nullptr;
        if (desc.history) {
            StagedHistoryEntry& entry = fx.history_entries.at(tex_idx);
            const auto back = static_cast<std::uint8_t>(1U - entry.front);
            dst = &entry.buffers.at(back);
            entry.front = back;
            entry.dirty = true;
        } else {
            const std::int32_t alloc = fx.texture_slots.at(tex_idx);
            if (alloc < 0) {
                return;
            }
            dst = &fx.transient_slots.at(static_cast<std::size_t>(alloc));
            fx.transient_written[tex_idx] = true;
        }
        const std::size_t count = std::min(staged.size(), dst->size());
        for (std::size_t at = 0; at < count; ++at) {
            (*dst)[at] = detail::quantize_compositor_texel(staged[at], desc.format);
        }
    }

    void run_mesh_pass(std::size_t pass_index) {
        if (!effects_frame_ || effects_frame_->active_scene == nullptr ||
            (effects_frame_->active_hdr == nullptr && effects_frame_->active_ldr == nullptr)) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        const Scene3D& scene = *fx.active_scene;
        const MeshPass3D& pass = scene.mesh_passes.at(pass_index);
        std::uint32_t target_w = fx.active_width;
        std::uint32_t target_h = fx.active_height;
        detail::HdrImage named_hdr;
        std::vector<std::array<float, 4>>* dst_buf = nullptr;
        StagedHistoryEntry* flip_entry = nullptr;
        const CompositorTextureDesc* target_desc = nullptr;
        std::size_t target_tex_idx = 0;
        WorldTarget out_target = fx.active_hdr != nullptr
                                     ? *fx.active_hdr
                                     : WorldTarget{.bytes = fx.active_ldr, .hdr = nullptr};
        if (pass.output == kCompositorOutputScreen) {
            if (pass.clear_output) {
                const Float4 clear{pass.clear_color.r, pass.clear_color.g, pass.clear_color.b,
                                   pass.clear_color.a};
                const std::size_t count = std::size_t{target_w} * target_h;
                for (std::size_t at = 0; at < count; ++at) {
                    out_target.store(at, clear);
                }
            }
        } else {
            target_tex_idx = static_cast<std::size_t>(pass.output);
            target_desc = &scene.effect_textures.at(target_tex_idx);
            const auto size = fx.texture_sizes.at(target_tex_idx);
            target_w = size[0];
            target_h = size[1];
            const std::size_t pixels = std::size_t{target_w} * target_h;
            named_hdr.width = target_w;
            named_hdr.height = target_h;
            named_hdr.pixels.assign(pixels * 4, 0.0F);
            bool clear_now = pass.clear_output;
            const std::vector<std::array<float, 4>>* src_buf = nullptr;
            if (target_desc->history) {
                if (!fx.has_history[target_tex_idx]) {
                    return;
                }
                StagedHistoryEntry& entry = fx.history_entries.at(target_tex_idx);
                const auto back = static_cast<std::uint8_t>(1U - entry.front);
                dst_buf = &entry.buffers.at(back);
                flip_entry = &entry;
                if (!clear_now) {
                    src_buf = &entry.buffers.at(entry.front);
                }
            } else {
                const std::int32_t alloc = fx.texture_slots.at(target_tex_idx);
                if (alloc < 0) {
                    return;
                }
                dst_buf = &fx.transient_slots.at(static_cast<std::size_t>(alloc));
                if (!fx.transient_written[target_tex_idx]) {
                    clear_now = true;
                } else if (!clear_now) {
                    src_buf = dst_buf;
                }
            }
            if (clear_now) {
                const std::array<float, 4> clear =
                    detail::quantize_compositor_texel({pass.clear_color.r, pass.clear_color.g,
                                                       pass.clear_color.b, pass.clear_color.a},
                                                      target_desc->format);
                for (std::size_t at = 0; at < pixels; ++at) {
                    for (std::size_t c = 0; c < 4; ++c) {
                        named_hdr.pixels[(at * 4) + c] = clear.at(c);
                    }
                }
            } else if (src_buf != nullptr) {
                for (std::size_t at = 0; at < pixels && at < src_buf->size(); ++at) {
                    const std::array<float, 4>& px = (*src_buf)[at];
                    for (std::size_t c = 0; c < 4; ++c) {
                        named_hdr.pixels[(at * 4) + c] = px.at(c);
                    }
                }
            }
            out_target = {.bytes = nullptr, .hdr = &named_hdr};
        }
        if (fx.active_camera != nullptr && fx.active_lights != nullptr &&
            fx.active_maps != nullptr && fx.active_corners != nullptr && !mesh_draws_.empty()) {
            const Mat4 seen_from = multiply(scene.projection, scene.camera);
            std::vector<detail::MeshDraw> matching;
            matching.reserve(mesh_draws_.size());
            for (const detail::MeshDraw& draw : mesh_draws_) {
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    (draw.layers & pass.layer_mask) == 0) {
                    continue;
                }
                const bool source_blended = draw.material.transparency == Transparency::Alpha;
                if ((pass.queue == MeshPassQueue::Opaque && source_blended) ||
                    (pass.queue == MeshPassQueue::Transparent && !source_blended)) {
                    continue;
                }
                detail::MeshDraw effective = draw;
                if (pass.override_material.has_value()) {
                    effective.material = *pass.override_material;
                }
                if (pass.override_cull.has_value()) {
                    effective.material.cull = *pass.override_cull;
                }
                const detail::Bounds& bounds = find_mesh(effective.mesh).bounds;
                if (effective.material.shader == ShaderId::None &&
                    !detail::box_in_view(multiply(seen_from, effective.transform), bounds.low,
                                         bounds.high)) {
                    continue;
                }
                matching.push_back(effective);
            }
            const std::vector<std::size_t> draw_order = detail::mesh_draw_order(
                std::span<const detail::MeshDraw>(matching), scene,
                [&](std::size_t at) { return find_mesh(matching[at].mesh).bounds; });
            const bool uses_depth = pass.depth_test || pass.depth_write;
            const std::span<float> depth_span =
                uses_depth ? fx.active_depth_mut : std::span<float>{};
            const bool size_mismatch =
                out_target.width() != fx.active_width || out_target.height() != fx.active_height;
            detail::MeshMaps pass_maps = *fx.active_maps;
            if (size_mismatch) {
                pass_maps.ao = {};
                pass_maps.ssr = {};
                pass_maps.ray_shadows = {};
                pass_maps.gi = {};
                pass_maps.sdfgi = {};
                pass_maps.restir = {};
                pass_maps.ao_width = 0;
            }
            const auto shade_pass_color = [&](const MeshShader& shader,
                                              const MeshFragment& fragment, std::size_t at) {
                const Material3D& material = *shader.material;
                const bool blended = material.transparency == Transparency::Alpha;
                const std::uint32_t out_w = out_target.width();
                const std::uint32_t out_h = out_target.height();
                if (out_w == 0U || out_h == 0U) {
                    return false;
                }
                const auto px = static_cast<std::uint32_t>(at % out_w);
                const auto py = static_cast<std::uint32_t>(at / out_w);
                std::array<std::uint32_t, 2> sample_at{px, py};
                if (size_mismatch && fx.active_width > 0U && fx.active_height > 0U) {
                    sample_at[0] =
                        std::min(static_cast<std::uint32_t>(((static_cast<float>(px) + 0.5F) *
                                                             static_cast<float>(fx.active_width)) /
                                                            static_cast<float>(out_w)),
                                 fx.active_width - 1U);
                    sample_at[1] =
                        std::min(static_cast<std::uint32_t>(((static_cast<float>(py) + 0.5F) *
                                                             static_cast<float>(fx.active_height)) /
                                                            static_cast<float>(out_h)),
                                 fx.active_height - 1U);
                }
                const auto color = shade_mesh_pixel(shader, fragment, sample_at);
                if (!color) {
                    return false;
                }
                write_mesh_pixel(material, blended, *color, out_target, at);
                return true;
            };
            for (const std::size_t index : draw_order) {
                draw_mesh(matching[index], *fx.active_camera, *fx.active_lights, pass_maps,
                          depth_span, out_target, shade_pass_color, *fx.active_corners, false, {},
                          {}, pass.depth_test, pass.depth_write, pass.depth_compare);
            }
        }
        if (target_desc != nullptr && dst_buf != nullptr) {
            const std::size_t pixels = std::size_t{target_w} * target_h;
            for (std::size_t at = 0; at < pixels; ++at) {
                (*dst_buf)[at] = detail::quantize_compositor_texel(
                    {named_hdr.pixels[at * 4], named_hdr.pixels[(at * 4) + 1],
                     named_hdr.pixels[(at * 4) + 2], named_hdr.pixels[(at * 4) + 3]},
                    target_desc->format);
            }
            if (flip_entry != nullptr) {
                flip_entry->front = static_cast<std::uint8_t>(1U - flip_entry->front);
                flip_entry->dirty = true;
            } else {
                fx.transient_written[target_tex_idx] = true;
            }
        }
    }

    struct Brightness {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint64_t version = 0;
        float value = 0.0F;
    };

    struct StagedFrameGeneration {
        detail::FramePrepared prepared;
        bool prepared_now = false;
        std::uint32_t kept_width = 0;
        std::uint32_t kept_height = 0;
        std::vector<float> kept_depth;
        std::vector<float> kept_motion;
        bool kept_now = false;
    };

    class PathBindings final : public detail::PathTextures {
    public:
        std::vector<std::array<Bound, detail::kMeshTextures>> slots;
        Bound sky_texture;
        Bound radiance_texture;

        [[nodiscard]] Float4 sample(std::size_t draw, std::size_t slot,
                                    std::array<float, 2> uv) const override {
            return slots[draw].at(slot).sample(uv[0], uv[1]);
        }
        [[nodiscard]] Float4 sky(bool radiance, std::array<float, 2> coords) const override {
            return (radiance ? radiance_texture : sky_texture).sample(coords[0], coords[1]);
        }
    };

    struct PreparedVisJob {
        std::uint32_t job_id = 0;
        std::size_t job_index = 0;
        const SoftwareMesh* mesh = nullptr;
        MeshShader shader;
        std::vector<detail::MeshCorner> corners;
    };

    struct FrameExec {
        std::vector<detail::GraphResource> mesh_inputs;
        detail::GraphResource mesh_draws_res = std::numeric_limits<detail::GraphResource>::max();
        detail::GraphResource cluster_args_res = std::numeric_limits<detail::GraphResource>::max();
        detail::GraphResource hzb_current_res = std::numeric_limits<detail::GraphResource>::max();
        detail::GraphResource hzb_previous_res = std::numeric_limits<detail::GraphResource>::max();
        detail::GraphResource lighting = std::numeric_limits<detail::GraphResource>::max();

        [[nodiscard]] std::vector<detail::GraphResource> mesh_reads(bool with_lighting) const {
            auto reads = mesh_inputs;
            if (with_lighting && lighting != std::numeric_limits<detail::GraphResource>::max()) {
                reads.push_back(lighting);
            }
            return reads;
        }
        std::size_t render_pixels = 0;
        Image* frame_target = nullptr;
        const detail::HdrImage* post_src_hdr = nullptr;
        std::unique_ptr<detail::MeshSceneUniforms> lights;
        std::uint64_t taa_prev_frames = 0;
        Fsr2State* fsr2_existing = nullptr;
        std::unique_ptr<Fsr2State> fsr2_new_state;
        Fsr2State* fsr2_active = nullptr;

        std::vector<float> depth;
        std::vector<float> prime_depth;
        std::vector<float> prepass_depth;
        std::vector<float> velocity;
        std::vector<std::array<float, 4>> normal_roughness;
        std::vector<float> ray_shadows;
        std::vector<float> ray_reflections;
        std::vector<float> ray_light;
        std::vector<float> sdfgi_light;
        std::vector<float> restir;
        std::vector<float> curr_hzb_pyramid;
        std::vector<float> sss_light;
        std::vector<float> blend_slots;
        std::vector<float> blend_world;
        std::vector<std::size_t> blend_at;
        std::vector<float> taa_resolved;
        std::vector<float> ext_motion;
        std::vector<float> blur_motion_staged;
        std::vector<float> directional;
        std::vector<float> positional;
        std::vector<detail::MeshProbeUniforms> probes;
        std::vector<std::size_t> order;
        std::vector<std::size_t> hzb_pass2_ordinary;
        std::vector<std::uint8_t> hzb_occluded_ordinary;
        std::vector<std::size_t> pass2_draws;
        std::vector<std::size_t> vis_jobs;
        std::unordered_map<MeshId, std::size_t> vis_mesh_to_job;
        std::vector<std::array<std::uint32_t, 2>> vis_buffer;
        std::vector<PreparedVisJob> prepared_vis_jobs;
        std::vector<std::uint8_t> small_tri_counted_jobs;
        std::vector<ClipVertex> corners;
        std::vector<DepthTie> color_ties;
        std::vector<DepthTie> prepass_ties;
        std::vector<float> taa_prev_velocity;
        std::vector<detail::HdrImage> glow_levels;
        std::vector<detail::RayShadowLight> traced_lights;

        detail::HdrImage world;
        detail::HdrImage upscaled;
        detail::HdrImage dof_out;
        detail::HdrImage blur_out;
        detail::HdrImage ssr_saved_sky;
        detail::HdrImage taa_prev_color;
        detail::HdrImage glow_horiz;
        Brightness brightness_staged;
        std::optional<Brightness> brightness_prev;
        detail::SsaoImage normals;
        detail::SsaoImage ao;
        detail::SsrImage reflections;
        detail::SsrImage ssr_prev_image;

        detail::FrameGraph graph;
        std::optional<Error> error;
        std::optional<detail::ShadowPlan> shadow_plan;
        detail::FogVolume fog_volume;
        PathBindings path_bindings;
        Fsr2Camera fsr2_camera;
        Image compat_world;
        Image ldr;
        FogState fog_staged;
        detail::LightClusters clusters;
        TaaHistory taa_staged;
        SsrHistory ssr_staged;
        StagedFrameGeneration gen_staged;
        HzbHistory hzb_staged;
        detail::RayShadowFrame ray_frame;
        detail::MeshMaps maps;
        std::array<Image, detail::kGlowLevels> compat_glow;
        detail::PathScene paths;
        detail::MeshBlendTable blend_table;

        std::uint32_t scene_w = 0;
        std::uint32_t scene_h = 0;
        std::uint32_t display_w = 0;
        std::uint32_t display_h = 0;
        float luminance = 1.0F;
        std::array<float, 2> sky_jitter{};
        std::array<float, 2> fsr2_prev_jitter{};
        std::array<float, 2> fsr2_next_jitter{};
        std::optional<detail::RayGI> ray_gi_opt;
        std::optional<detail::RayReflection> ray_reflection_opt;
        std::array<std::uint32_t, 3> fog_size{};
        detail::Fsr2Clock fsr2_prev_clock;
        detail::Fsr2Clock fsr2_next_clock;
        std::optional<detail::ManyLights> many_lights_opt;
        std::optional<detail::RayOcclusion> ray_occlusion_opt;

        Mat4 view_projection{};
        Mat4 taa_prev_vp{};
        Mat4 fsr2_prev_vp{};
        Mat4 fsr2_next_vp{};
        Mat4 blur_prev_vp{};
        Mat4 gen_prev_vp{};
        MotionBlurState blur_staged;
        detail::SsrCamera ssr_seen;
        detail::SsrCamera ssr_prev_camera;
        detail::MeshCameraUniforms camera;

        bool capture = false;
        bool forward = false;
        bool path_traced = false;
        bool compat_effects = false;
        bool post = false;
        bool fsr2 = false;
        bool fsr3 = false;
        bool effects = false;
        bool post_tonemap = false;
        bool has_meshes = false;
        bool has_splats = false;
        bool has_geometry = false;
        bool world_active = false;
        bool deferred_sky = false;
        bool using_prime = false;
        bool scene_initialized = false;
        bool hzb_active = false;
        bool hzb_updated = false;
        bool taa = false;
        bool taa_was_primed = false;
        bool taa_updated = false;
        bool taa_reset_primed = false;
        bool ssr = false;
        bool ssr_was_primed = false;
        bool ssr_updated = false;
        bool ssao = false;
        bool has_rays = false;
        bool sdfgi = false;
        bool has_blur = false;
        bool has_gen = false;
        bool motion = false;
        bool has_prepass = false;
        bool prepass_ran = false;
        bool effect_normals = false;
        bool subsurface = false;
        bool blending = false;
        bool fog_updated = false;
        bool blur_updated = false;
        bool gen_updated = false;
        bool fsr2_updated = false;
        bool fsr2_first_frame = false;
        bool fsr2_reset_existing = false;
        bool brightness_updated = false;
        bool has_fog_sky = false;
        bool any_pass2_pending = false;
        bool pass2_done = false;
        bool pass2_merged = false;
        bool any_vis_jobs = false;
        bool vis_buffer_resolved = false;
        bool vis_stats_counted = false;
        bool rays_built = false;
        bool sss_scattered = false;
        bool blur_was_primed = false;
        bool gen_was_primed = false;
        SwFormat frame_format = SwFormat::Rgba8Unorm;

        [[nodiscard]] WorldTarget active_world_target() {
            if (forward || capture) {
                return {.bytes = nullptr, .hdr = &world};
            }
            if (compat_effects || post) {
                return {.bytes = &compat_world, .hdr = nullptr};
            }
            return {.bytes = frame_target, .hdr = nullptr};
        }

        [[nodiscard]] std::span<float> active_depth_span() {
            return using_prime ? std::span<float>(prime_depth) : std::span<float>(depth);
        }

        [[nodiscard]] const detail::HdrImage& display_hdr() const {
            return fsr2 ? upscaled : world;
        }

        [[nodiscard]] const detail::HdrImage& current_post_hdr() const {
            return post_src_hdr != nullptr ? *post_src_hdr : display_hdr();
        }
    };

    static bool has_clustered_lights(const Scene3D& scene) {
        if (scene.method != RenderMethod::ForwardPlus) {
            return false;
        }
        const std::size_t limit = std::min(scene.lights.size(), kMaxLights3D);
        for (std::size_t i = 0; i < limit; ++i) {
            if (scene.lights[i].type != LightType::Directional) {
                return true;
            }
        }
        return false;
    }

    bool scene_has_subsurface_draw(const Scene3D& scene) const {
        const auto check = [&](const Material3D& mat, std::uint32_t layers, ShadowCasting sh) {
            return sh != ShadowCasting::ShadowsOnly && (layers & scene.camera_layer_mask) != 0 &&
                   detail::draws_subsurface(mat);
        };
        return std::ranges::any_of(
                   mesh_draws_,
                   [&](const auto& d) { return check(d.material, d.layers, d.shadows); }) ||
               std::ranges::any_of(cluster_jobs_, [&](const auto& j) {
                   return check(j.material, j.layers, j.shadows);
               });
    }

    bool scene_has_blend_draw(const Scene3D& scene) const {
        const auto check = [&](const Material3D& mat, std::uint32_t layers, ShadowCasting sh) {
            if (sh == ShadowCasting::ShadowsOnly || (layers & scene.camera_layer_mask) == 0 ||
                !detail::draws_mesh_blend(mat)) {
                return false;
            }
            const SoftwareShader* game = find_shader(mat.shader);
            return game == nullptr || !game->vertex.has_value();
        };
        return std::ranges::any_of(
                   mesh_draws_,
                   [&](const auto& d) { return check(d.material, d.layers, d.shadows); }) ||
               std::ranges::any_of(cluster_jobs_, [&](const auto& j) {
                   return check(j.material, j.layers, j.shadows);
               });
    }

    void activate_effects_context(FrameExec& exec, const Scene3D& scene, EffectCallback point,
                                  bool has_normals, bool is_tonemap, bool is_upscaled_hdr) {
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        fx.active_scene = &scene;
        fx.active_has_depth = detail::effect_point_has_depth(point);
        fx.active_has_normals = has_normals && fx.active_has_depth;
        if (is_tonemap) {
            fx.active_hdr = nullptr;
            fx.active_ldr = &exec.ldr;
            fx.active_width = exec.ldr.width;
            fx.active_height = exec.ldr.height;
            fx.active_depth = {};
            fx.active_depth_mut = {};
            fx.active_normals = {};
            fx.active_camera = nullptr;
            fx.active_lights = nullptr;
            fx.active_maps = nullptr;
            fx.active_corners = nullptr;
            return;
        }
        if (exec.forward) {
            const detail::HdrImage& src = is_upscaled_hdr ? exec.display_hdr() : exec.world;
            fx.active_hdr = nullptr;
            fx.active_ldr = nullptr;
            fx.active_width = src.width;
            fx.active_height = src.height;
        } else {
            fx.active_hdr = nullptr;
            fx.active_ldr = &exec.compat_world;
            fx.active_width = exec.compat_world.width;
            fx.active_height = exec.compat_world.height;
        }
        if (fx.active_has_depth) {
            const std::span<float> dep = exec.active_depth_span();
            fx.active_depth = dep;
            fx.active_depth_mut = dep;
            if (fx.active_has_normals && exec.normals.values.size() >= exec.render_pixels * 4) {
                if (exec.normal_roughness.size() != exec.render_pixels) {
                    exec.normal_roughness.resize(exec.render_pixels);
                    for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                        for (std::size_t c = 0; c < 4; ++c) {
                            exec.normal_roughness[at].at(c) = exec.normals.values[(at * 4) + c];
                        }
                    }
                }
                fx.active_normals = exec.normal_roughness;
            } else {
                fx.active_normals = {};
            }
            fx.active_camera = exec.scene_initialized ? &exec.camera : nullptr;
            fx.active_lights = exec.scene_initialized ? exec.lights.get() : nullptr;
            fx.active_maps = exec.scene_initialized ? &exec.maps : nullptr;
            fx.active_corners = exec.scene_initialized ? &exec.corners : nullptr;
        } else {
            fx.active_depth = {};
            fx.active_depth_mut = {};
            fx.active_normals = {};
            fx.active_camera = nullptr;
            fx.active_lights = nullptr;
            fx.active_maps = nullptr;
            fx.active_corners = nullptr;
        }
    }

    void deactivate_effects_context() {
        if (!effects_frame_) {
            return;
        }
        EffectsFrame& fx = *effects_frame_;
        fx.active_scene = nullptr;
        fx.active_hdr = nullptr;
        fx.active_ldr = nullptr;
        fx.active_depth = {};
        fx.active_depth_mut = {};
        fx.active_normals = {};
        fx.active_has_depth = false;
        fx.active_has_normals = false;
        fx.active_camera = nullptr;
        fx.active_lights = nullptr;
        fx.active_maps = nullptr;
        fx.active_corners = nullptr;
    }

    static WorldTarget effect_hdr_target(FrameExec& exec, bool is_upscaled_hdr) {
        if (is_upscaled_hdr && exec.fsr2) {
            return {.bytes = nullptr, .hdr = &exec.upscaled};
        }
        return {.bytes = nullptr, .hdr = &exec.world};
    }

    void add_effect_graph_passes(FrameExec& exec, const Scene3D& scene, EffectCallback point,
                                 detail::GraphResource scr, detail::GraphResource dep,
                                 detail::GraphResource norm, bool has_norm, bool is_upscaled_hdr) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        if (!effects_frame_ || !exec.effects) {
            return;
        }
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        EffectsFrame& fx = *effects_frame_;
        const bool is_tonemap = point == EffectCallback::PostTonemap;
        const bool is_display = is_tonemap || point == EffectCallback::PostUpscale;
        const std::uint32_t sw = is_display ? exec.display_w : exec.scene_w;
        const std::uint32_t sh = is_display ? exec.display_h : exec.scene_h;
        const SwFormat sfmt = sw_effect_screen_format(point, exec.forward, exec.frame_format);
        const bool has_depth = detail::effect_point_has_depth(point);

        for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
            if (step.callback != point) {
                continue;
            }
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                const std::size_t idx = step.index;
                const MeshPass3D& mp = scene.mesh_passes[idx];
                detail::GraphPassDesc pass;
                pass.name = "mesh_pass_" + std::to_string(idx);
                pass.kind = GraphPassKind::Render;
                pass.side_effects = mp.depth_write;
                const bool full_size = mp.output == kCompositorOutputScreen ||
                                       fx.texture_sizes.at(static_cast<std::size_t>(mp.output)) ==
                                           std::array{exec.scene_w, exec.scene_h};
                pass.reads = exec.mesh_reads(full_size);
                if (has_depth && (mp.depth_test || mp.depth_write) && dep != kNoRes) {
                    pass.reads.push_back(dep);
                    if (mp.depth_write) {
                        pass.writes.push_back(dep);
                    }
                }
                if (mp.output == kCompositorOutputScreen) {
                    if (!mp.clear_output) {
                        pass.reads.push_back(scr);
                    }
                    pass.writes.push_back(scr);
                } else {
                    const auto tex_idx = static_cast<std::size_t>(mp.output);
                    const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                    const GraphResource res = fx.texture_resources.at(tex_idx);
                    if (!mp.clear_output && (desc.history || fx.planned_written[tex_idx])) {
                        pass.reads.push_back(res);
                    }
                    pass.writes.push_back(res);
                    fx.planned_written[tex_idx] = true;
                }
                exec.graph.add_pass(
                    std::move(pass), [this, &exec, &scene, point, idx, is_tonemap,
                                      is_upscaled_hdr](const detail::GraphContext&) {
                        const WorldTarget hdr_target = effect_hdr_target(exec, is_upscaled_hdr);
                        activate_effects_context(exec, scene, point, false, is_tonemap,
                                                 is_upscaled_hdr);
                        if (exec.forward && !is_tonemap) {
                            effects_frame_->active_hdr = &hdr_target;
                        }
                        run_mesh_pass(idx);
                        deactivate_effects_context();
                    });
                continue;
            }
            const std::size_t idx = step.index;
            const CompositorEffect3D& effect = scene.effects[idx];
            const bool compute = is_compositor_compute(effect.shader);
            bool writes_screen = false;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                if (effect.outputs.at(o) == kCompositorOutputScreen) {
                    writes_screen = true;
                    break;
                }
            }
            detail::GraphPassDesc pass;
            pass.name = "compositor_" + std::to_string(idx);
            pass.kind = compute ? GraphPassKind::Compute : GraphPassKind::Render;
            if (has_depth && dep != kNoRes) {
                pass.reads.push_back(dep);
            }
            const bool active_normals = has_depth && has_norm && norm != kNoRes;
            if (active_normals && effect.normal_roughness) {
                pass.reads.push_back(norm);
            }
            if (writes_screen) {
                const GraphResource copy_res =
                    exec.graph.transient("effect screen", sw_color_shape(sfmt, {sw, sh}));
                exec.graph.add_pass({.name = "effect copy",
                                     .kind = GraphPassKind::Copy,
                                     .reads = {scr},
                                     .writes = {copy_res}},
                                    [this, &exec, &scene, point, idx, is_tonemap,
                                     is_upscaled_hdr](const detail::GraphContext&) {
                                        const WorldTarget hdr_target =
                                            effect_hdr_target(exec, is_upscaled_hdr);
                                        activate_effects_context(exec, scene, point, false,
                                                                 is_tonemap, is_upscaled_hdr);
                                        if (exec.forward && !is_tonemap) {
                                            effects_frame_->active_hdr = &hdr_target;
                                        }
                                        run_effect_copy(idx);
                                        deactivate_effects_context();
                                    });
                pass.reads.push_back(copy_res);
            } else {
                pass.reads.push_back(scr);
            }
            for (const std::int32_t named : effect.named_textures) {
                if (named >= 0) {
                    const GraphResource res =
                        fx.texture_resources.at(static_cast<std::size_t>(named));
                    if (std::ranges::find(pass.reads, res) == pass.reads.end()) {
                        pass.reads.push_back(res);
                    }
                }
            }
            std::vector<std::tuple<std::uint32_t, GraphResource, GraphResource>> staged_copies;
            std::uint32_t staged_mask = 0U;
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                const std::int32_t out = effect.outputs.at(o);
                const GraphResource dst =
                    out == kCompositorOutputScreen
                        ? scr
                        : fx.texture_resources.at(static_cast<std::size_t>(out));
                bool has_storage = false;
                if (out == kCompositorOutputScreen) {
                    has_storage = !is_tonemap && sfmt == SwFormat::Rgba16Float;
                } else {
                    has_storage = scene.effect_textures.at(static_cast<std::size_t>(out)).format ==
                                  CompositorTextureFormat::Rgba16f;
                }
                if (compute && !has_storage) {
                    std::uint32_t tw = sw;
                    std::uint32_t th = sh;
                    if (out >= 0) {
                        const auto sz = fx.texture_sizes.at(static_cast<std::size_t>(out));
                        tw = sz[0];
                        th = sz[1];
                    }
                    const GraphResource stage_res = exec.graph.transient(
                        "compositor stage",
                        sw_color_shape(SwFormat::Rgba16Float, {.width = tw, .height = th}, true));
                    pass.writes.push_back(stage_res);
                    staged_mask |= (1U << o);
                    staged_copies.emplace_back(o, stage_res, dst);
                } else if (std::ranges::find(pass.writes, dst) == pass.writes.end()) {
                    pass.writes.push_back(dst);
                }
                if (out >= 0) {
                    fx.planned_written[static_cast<std::size_t>(out)] = true;
                }
            }
            const bool effect_uses_normals = active_normals && effect.normal_roughness;
            exec.graph.add_pass(std::move(pass), [this, &exec, &scene, point, idx,
                                                  effect_uses_normals, is_tonemap, is_upscaled_hdr,
                                                  writes_screen,
                                                  staged_mask](const detail::GraphContext&) {
                const WorldTarget hdr_target = effect_hdr_target(exec, is_upscaled_hdr);
                activate_effects_context(exec, scene, point, effect_uses_normals, is_tonemap,
                                         is_upscaled_hdr);
                if (exec.forward && !is_tonemap) {
                    effects_frame_->active_hdr = &hdr_target;
                }
                run_effect_pass(idx, writes_screen, staged_mask);
                deactivate_effects_context();
            });
            for (const auto& [o, stage_res, dst] : staged_copies) {
                exec.graph.add_pass({.name = "compositor stage copy",
                                     .kind = GraphPassKind::Render,
                                     .reads = {stage_res},
                                     .writes = {dst}},
                                    [this, &exec, &scene, point, idx, o, is_tonemap,
                                     is_upscaled_hdr](const detail::GraphContext&) {
                                        const WorldTarget hdr_target =
                                            effect_hdr_target(exec, is_upscaled_hdr);
                                        activate_effects_context(exec, scene, point, false,
                                                                 is_tonemap, is_upscaled_hdr);
                                        if (exec.forward && !is_tonemap) {
                                            effects_frame_->active_hdr = &hdr_target;
                                        }
                                        run_effect_stage_copy(idx, o);
                                        deactivate_effects_context();
                                    });
            }
        }
    }

    float make_tie_far(const Scene3D& scene) const {
        return scene.projection[10] != 0.0F ? scene.projection[14] / scene.projection[10] : 0.0F;
    }

    DepthTie make_depth_tie(const Scene3D& scene, float tie_far, std::size_t draw_idx) const {
        const detail::MeshDraw& draw = mesh_draws_[draw_idx];
        const SoftwareMesh& draw_mesh = find_mesh(draw.mesh);
        const std::uint32_t tie_mesh =
            draw_mesh.tie_mesh != 0U ? draw_mesh.tie_mesh : static_cast<std::uint32_t>(draw.mesh);
        const float d = detail::mesh_draw_depth(draw, draw_mesh.bounds, scene);
        int layer = 0;
        if (tie_far > 0.0F && std::isfinite(tie_far)) {
            layer = std::clamp(static_cast<int>(std::floor(
                                   d * static_cast<float>(detail::kMeshDepthLayers) / tie_far)),
                               0, detail::kMeshDepthLayers - 1);
        }
        return DepthTie{.valid = true,
                        .layer = layer,
                        .mesh = tie_mesh,
                        .depth = d,
                        .ordinal = mesh_draw_ordinals_[draw_idx],
                        .primitive = 0};
    }

    void rebuild_mesh_order(FrameExec& exec, const Scene3D& scene) const {
        const Mat4 seen_from = multiply(scene.projection, scene.camera);
        std::vector<std::size_t> rebuilt;
        rebuilt.reserve(mesh_draws_.size());
        for (const std::size_t i : detail::mesh_draw_order(
                 std::span<const detail::MeshDraw>(mesh_draws_), scene,
                 [&](std::size_t at) { return find_mesh(mesh_draws_[at].mesh).bounds; })) {
            if (i < exec.hzb_occluded_ordinary.size() && exec.hzb_occluded_ordinary[i] != 0U) {
                continue;
            }
            const detail::MeshDraw& draw = mesh_draws_[i];
            const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
            if (draw.material.shader != ShaderId::None ||
                detail::box_in_view(multiply(seen_from, draw.transform), bounds.low, bounds.high)) {
                rebuilt.push_back(i);
            }
        }
        exec.order.swap(rebuilt);
    }

    static const detail::ShadowPlan& shadow_plan_for(FrameExec& exec, const Scene3D& scene) {
        if (!exec.shadow_plan) {
            exec.shadow_plan = detail::plan_shadows(scene, kMaxTextureSize);
        }
        return *exec.shadow_plan;
    }

    void init_mesh_exec(FrameExec& exec, const Scene3D& scene) {
        if (exec.scene_initialized) {
            return;
        }
        exec.scene_initialized = true;
        const bool clustered = scene.method == RenderMethod::ForwardPlus;
        if (clustered) {
            decal_atlas_.update(scene);
        }
        const detail::DecalAtlas& decal_atlas = decal_atlas_.atlas();
        exec.clusters =
            clustered ? detail::build_clusters(scene, exec.scene_w, exec.scene_h, &decal_atlas)
                      : detail::LightClusters{};
        exec.depth.assign(exec.render_pixels, 0.0F);
        exec.camera = detail::mesh_camera_uniforms(scene);
        Mat4 previous = exec.view_projection;
        if (exec.taa) {
            exec.camera = detail::taa_camera_uniforms(
                scene, exec.sky_jitter, exec.taa_was_primed ? exec.taa_prev_vp : previous);
            if (exec.taa_was_primed) {
                previous = exec.taa_prev_vp;
            }
        } else if (exec.fsr2) {
            exec.camera = detail::taa_camera_uniforms(scene, exec.fsr2_camera.jitter,
                                                      exec.fsr2_camera.previous);
            previous = exec.fsr2_camera.previous;
        } else if (exec.has_gen || exec.has_blur) {
            if (exec.has_gen && exec.gen_was_primed) {
                previous = exec.gen_prev_vp;
            } else if (exec.has_blur && exec.blur_was_primed) {
                previous = exec.blur_prev_vp;
            }
            exec.camera = detail::taa_camera_uniforms(scene, {0.0F, 0.0F}, previous);
        }

        const detail::HzbPyramidView prev_hzb_view =
            exec.hzb_active && exec.hzb_staged.primed
                ? detail::HzbPyramidView{.data = exec.hzb_staged.pyramid,
                                         .width = exec.hzb_staged.width,
                                         .height = exec.hzb_staged.height,
                                         .levels = exec.hzb_staged.levels,
                                         .offsets = exec.hzb_staged.offsets}
                : detail::HzbPyramidView{};
        const bool need_ray_scene = exec.has_rays || exec.sdfgi;
        std::vector<std::pair<std::uint64_t, detail::MeshDraw>> expanded_draws;
        expanded_draws.reserve(cluster_jobs_.size());
        std::unordered_map<ClusterMeshId, bool> feedback_reset;
        for (SoftwareClusterJob& job : cluster_jobs_) {
            const SoftwareClusterMesh* found = find_cluster_mesh(job.mesh);
            if (found == nullptr) {
                continue;
            }
            if (!need_ray_scene && job.shadows == ShadowCasting::ShadowsOnly) {
                if (!exec.capture) {
                    if (const auto live_it = cluster_meshes_.find(job.mesh);
                        live_it != cluster_meshes_.end()) {
                        if (feedback_reset.try_emplace(job.mesh, true).second) {
                            live_it->second.feedback.assign(live_it->second.group_count, 0U);
                        }
                    }
                }
                continue;
            }
            const SoftwareClusterMesh& data = *found;
            ClusterDrawView effective = job.view;
            const detail::MeshPassClusterProtection protection =
                detail::mesh_pass_cluster_protection(scene, job.layers, job.material.transparency);
            const bool block_hzb = protection.block_hzb;
            const bool keep_all_faces = protection.keep_all_faces;
            const bool keep_all_clusters = protection.keep_all_clusters;
            if (job.shadows == ShadowCasting::ShadowsOnly ||
                job.shadows == ShadowCasting::DoubleSided ||
                job.material.shader != ShaderId::None || keep_all_clusters) {
                effective.enable_culling = false;
                effective.cull_back_faces = false;
                effective.plane_count = 0;
            } else if (keep_all_faces) {
                effective.cull_back_faces = false;
            }
            const double max_extent = cluster_draw_max_extent(data.max_extent, effective.camera);
            const auto capacity = static_cast<std::uint32_t>(data.indices.size());
            const bool want_cut =
                need_ray_scene && job.shadows == ShadowCasting::On && effective.enable_culling;
            const std::uint32_t vis_base = want_cut ? capacity : 0U;
            const std::uint32_t vis2_base = vis_base + capacity;
            detail::ClusterCullUniforms uniforms = detail::make_cluster_cull_uniforms(
                data.group_count, data.cluster_count, capacity, 0U, vis_base, 0U, want_cut,
                max_extent, effective);
            const bool hzb_eligible = exec.hzb_active && !block_hzb && effective.enable_culling &&
                                      (job.layers & scene.camera_layer_mask) != 0 &&
                                      job.material.transparency != Transparency::Alpha &&
                                      job.material.shader == ShaderId::None &&
                                      job.shadows != ShadowCasting::DoubleSided &&
                                      job.shadows != ShadowCasting::ShadowsOnly;
            const bool use_prev_hzb = hzb_eligible && exec.hzb_staged.primed;
            if (use_prev_hzb) {
                detail::set_cluster_cull_hzb(uniforms, 1U, job.previous,
                                             exec.hzb_staged.prev_jittered_vp, prev_hzb_view.width,
                                             prev_hzb_view.height, prev_hzb_view.levels,
                                             prev_hzb_view.offsets, vis2_base);
            }
            detail::ClusterCullOutput culled =
                detail::cull_clusters(data.groups, data.clusters, data.indices, uniforms,
                                      use_prev_hzb ? &prev_hzb_view : nullptr);
            if (!exec.capture) {
                if (const auto live_it = cluster_meshes_.find(job.mesh);
                    live_it != cluster_meshes_.end()) {
                    std::vector<std::uint32_t>& dst = live_it->second.feedback;
                    if (feedback_reset.try_emplace(job.mesh, true).second) {
                        dst.assign(live_it->second.group_count, 0U);
                    }
                    const std::size_t n = std::min(dst.size(), culled.group_feedback.size());
                    for (std::size_t g = 0; g < n; ++g) {
                        dst[g] = merge_cluster_feedback(dst[g], culled.group_feedback[g]);
                    }
                }
            }
            if (job.shadows != ShadowCasting::ShadowsOnly) {
                stats_.clusters_drawn += culled.clusters_drawn;
                stats_.clusters_culled += culled.clusters_culled;
            }
            const bool any_culled = culled.clusters_culled > 0U || culled.clusters_pending > 0U;
            const auto vis_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
            job.vis_mesh_id = vis_id;
            const std::uint32_t cut_counts_at = detail::cluster_cut_counts_at(0U, data.group_count);
            const std::uint32_t vis_counts_at =
                detail::cluster_vis_counts_at(0U, data.group_count, data.cluster_count);
            const std::uint32_t vis_offsets_at =
                detail::cluster_vis_offsets_at(0U, data.group_count, data.cluster_count);
            const auto cut_counts = std::span<const std::uint32_t>(culled.scratch)
                                        .subspan(cut_counts_at, data.cluster_count);
            const auto vis_counts = std::span<const std::uint32_t>(culled.scratch)
                                        .subspan(vis_counts_at, data.cluster_count);
            const auto vis_offsets = std::span<const std::uint32_t>(culled.scratch)
                                         .subspan(vis_offsets_at, data.cluster_count);
            if (culled.vis_args[0] > 0U) {
                job.has_vis_draw = true;
                std::vector<std::uint32_t> ranks =
                    use_prev_hzb && culled.clusters_pending > 0U
                        ? cluster_slice_tri_ranks(cut_counts, vis_counts, vis_offsets,
                                                  culled.vis_args[0], capacity)
                        : std::vector<std::uint32_t>{};
                const bool keep_for_rays =
                    need_ray_scene && (!any_culled || job.shadows != ShadowCasting::On);
                const ShadowCasting vis_shadows =
                    job.shadows == ShadowCasting::ShadowsOnly || keep_for_rays ? job.shadows
                                                                               : ShadowCasting::Off;
                const detail::MeshDraw vis_draw =
                    make_cluster_draw(data, culled.out_indices, vis_base, culled.vis_args[0], job,
                                      vis_shadows, vis_id, static_cast<std::uint32_t>(vis_id),
                                      std::move(ranks), job.shadows != ShadowCasting::ShadowsOnly);
                job.vis_eligible =
                    clustered && detail::is_visibility_eligible(scene, vis_draw, true);
                expanded_draws.emplace_back(job.ordinal, vis_draw);
            }
            if (need_ray_scene && any_culled && job.shadows == ShadowCasting::On &&
                culled.cut_args[0] > 0U) {
                const auto cut_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                expanded_draws.emplace_back(
                    job.ordinal,
                    make_cluster_draw(data, culled.out_indices, 0U, culled.cut_args[0], job,
                                      ShadowCasting::ShadowsOnly, cut_id, 0U, {}, false));
            }
            if (use_prev_hzb && culled.clusters_pending > 0U) {
                job.vis2_mesh_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                job.uniforms = uniforms;
                job.scratch = std::move(culled.scratch);
                job.out_indices = std::move(culled.out_indices);
                job.vis2_base = vis2_base;
                job.clusters_pending = culled.clusters_pending;
                exec.any_pass2_pending = true;
                if (!job.has_vis_draw) {
                    const detail::MeshDraw pending_draw{.mesh = job.vis2_mesh_id,
                                                        .transform = job.transform,
                                                        .material = job.material,
                                                        .layers = job.layers,
                                                        .shadows = job.shadows,
                                                        .previous = job.previous,
                                                        .lod = 0};
                    job.vis_eligible =
                        clustered && detail::is_visibility_eligible(scene, pending_draw, true);
                }
            }
        }
        merge_expanded_draws(expanded_draws);
        exec.vis_jobs.clear();
        exec.vis_mesh_to_job.clear();
        for (std::size_t j = 0; j < cluster_jobs_.size(); ++j) {
            SoftwareClusterJob& job = cluster_jobs_[j];
            if (!job.vis_eligible || (!job.has_vis_draw && job.clusters_pending == 0U)) {
                continue;
            }
            job.vis_job_id = static_cast<std::uint32_t>(exec.vis_jobs.size() + 1U);
            exec.vis_jobs.push_back(j);
            if (job.has_vis_draw) {
                exec.vis_mesh_to_job[job.vis_mesh_id] = j;
            }
            if (job.clusters_pending > 0U) {
                exec.vis_mesh_to_job[job.vis2_mesh_id] = j;
            }
        }
        exec.any_vis_jobs = !exec.vis_jobs.empty();
        exec.vis_buffer.clear();
        exec.vis_buffer_resolved = false;
        exec.vis_stats_counted = false;
        exec.small_tri_counted_jobs.clear();
        exec.prepared_vis_jobs.clear();

        const detail::ShadowPlan& plan = shadow_plan_for(exec, scene);
        exec.directional.assign(std::size_t{plan.directional_size} * plan.directional_size, 0.0F);
        exec.positional.assign(std::size_t{plan.positional_size} * plan.positional_size, 0.0F);
        exec.maps = {.uniforms = plan.uniforms.get(),
                     .directional = {.depths = exec.directional, .size = plan.directional_size},
                     .positional = {.depths = exec.positional, .size = plan.positional_size},
                     .radiance = radiance(scene),
                     .clusters = clustered ? &exec.clusters : nullptr,
                     .ao = {},
                     .ssr = {},
                     .ao_width = 0,
                     .probes = {},
                     .probe_cubes = nullptr,
                     .decal_atlas = clustered ? &decal_atlas : nullptr,
                     .fog = {},
                     .ray_shadows = {},
                     .gi = {},
                     .sdfgi = {},
                     .restir = {},
                     .restir_samples = 0};
        exec.lights =
            std::make_unique<detail::MeshSceneUniforms>(detail::mesh_scene_uniforms(scene));
        if (clustered) {
            detail::set_cluster_uniforms(*exec.lights, exec.clusters, &decal_atlas,
                                         scene.decals.filter);
        }
        exec.probes = detail::probe_uniforms(scene.reflections);
        if (exec.lights->reflections[0] > 0.0F) {
            exec.maps.probes = exec.probes;
            exec.maps.probe_cubes = &textures_.at(scene.reflections.atlas).cubes;
        }
        const Mat4 seen_from = multiply(scene.projection, scene.camera);
        exec.hzb_pass2_ordinary.clear();
        exec.hzb_occluded_ordinary.assign(mesh_draws_.size(), 0U);
        for (const std::size_t i : detail::mesh_draw_order(
                 std::span<const detail::MeshDraw>(mesh_draws_), scene,
                 [&](std::size_t at) { return find_mesh(mesh_draws_[at].mesh).bounds; })) {
            const detail::MeshDraw& draw = mesh_draws_[i];
            const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
            if (draw.material.shader != ShaderId::None ||
                detail::box_in_view(multiply(seen_from, draw.transform), bounds.low, bounds.high)) {
                if (exec.hzb_active && exec.hzb_staged.primed &&
                    !frame_cluster_meshes_.contains(draw.mesh) &&
                    detail::ordinary_hzb_eligible(scene, draw, false) &&
                    detail::hzb_aabb_occluded(draw.previous, exec.hzb_staged.prev_jittered_vp,
                                              bounds.low, bounds.high, prev_hzb_view)) {
                    exec.hzb_pass2_ordinary.push_back(i);
                    exec.hzb_occluded_ordinary[i] = 1U;
                    exec.any_pass2_pending = true;
                } else {
                    exec.order.push_back(i);
                }
            } else if (draw.shadows != ShadowCasting::ShadowsOnly) {
                ++stats_.meshes_culled;
            }
        }
        exec.normals = {.width = exec.scene_w, .height = exec.scene_h, .channels = 4, .values = {}};
        exec.ssr_seen = detail::ssr_camera(scene);
        if (exec.ssr && exec.ssr_was_primed) {
            exec.ssr_staged.image = exec.ssr_prev_image;
            exec.ssr_staged.camera = exec.ssr_prev_camera;
            exec.ssr_staged.primed = true;
        }
    }

    void run_shadow_passes(FrameExec& exec, const Scene3D& scene) {
        init_mesh_exec(exec, scene);
        const detail::ShadowPlan& plan = shadow_plan_for(exec, scene);
        ShadowPassScratch shadow_scratch;
        constexpr std::size_t kShadowCacheBytes = std::size_t{16} * 1024U * 1024U;
        std::size_t remaining = kShadowCacheBytes;
#ifdef SLASH_RENDER_TEST_HOOKS
        if (detail::software_shadow_probe != nullptr) {
            remaining = std::min(remaining, detail::software_shadow_probe->byte_limit);
        }
#endif
        for (const auto& pass : plan.passes) {
            draw_shadow_pass(pass, pass.positional ? exec.positional : exec.directional,
                             pass.positional ? plan.positional_size : plan.directional_size, scene,
                             exec.capture, remaining, shadow_scratch);
        }
        for (auto& job : cluster_jobs_) {
            job.shadow_cache = {};
        }
    }

    void run_fog_pass(FrameExec& exec, const Scene3D& scene) {
        init_mesh_exec(exec, scene);
        const detail::ShadowPlan& plan = shadow_plan_for(exec, scene);
        if (const FogState* existing_fog = find_state(fog_states_, frame_.target);
            existing_fog != nullptr) {
            exec.fog_staged = *existing_fog;
        }
        const detail::FogUniforms uniforms = detail::volumetric_fog_uniforms(
            scene, *exec.lights, exec.scene_w, exec.scene_h, exec.fog_staged.clock);
        const std::array<std::uint32_t, 3> size{uniforms.size[0], uniforms.size[1],
                                                uniforms.size[2]};
        const std::vector<Float4> items = detail::fog_items(scene, exec.scene_w, exec.scene_h);
        exec.fog_volume = detail::run_volumetric_fog(
            uniforms,
            {.shadows = plan.uniforms.get(),
             .directional = exec.maps.directional,
             .positional = exec.maps.positional,
             .radiance = exec.maps.radiance,
             .clusters = &exec.clusters,
             .voxel_gi = bound(scene.volumetric_fog.voxel_gi_atlas, false).level0(),
             .items = items},
            exec.fog_staged.density, scene.volumetric_fog.settings.use_filter);
        exec.fog_staged.density = exec.fog_volume.density;
        exec.fog_updated = true;
        detail::set_volumetric_fog(*exec.lights, scene, size);
        exec.maps.fog = exec.fog_volume.fog;
        if (detail::sky_draws(scene)) {
            if (exec.deferred_sky) {
                exec.fog_size = size;
                exec.has_fog_sky = true;
            } else {
                const WorldTarget target = exec.active_world_target();
                const auto w = static_cast<float>(target.width());
                const auto h = static_cast<float>(target.height());
                for (std::uint32_t y = 0; y < target.height(); ++y) {
                    for (std::uint32_t x = 0; x < target.width(); ++x) {
                        const std::size_t at = (std::size_t{y} * target.width()) + x;
                        const Float4 sky = target.load(at);
                        const detail::Float3 seen =
                            detail::fog_sky(exec.fog_volume.fog, size, exec.lights->volumetric_fog,
                                            {(static_cast<float>(x) + 0.5F) / w,
                                             (static_cast<float>(y) + 0.5F) / h},
                                            {sky[0], sky[1], sky[2]});
                        target.store(at, {seen[0], seen[1], seen[2], sky[3]});
                    }
                }
            }
        }
    }

    std::vector<std::size_t> run_hzb_pass2(FrameExec& exec, const Scene3D& scene,
                                           std::span<const float> pass1_depth) {
        std::vector<std::size_t> drawn;
        if (exec.pass2_done || (!exec.any_pass2_pending && !exec.hzb_active)) {
            return drawn;
        }
        exec.pass2_done = true;
        const std::uint32_t w = exec.scene_w;
        const std::uint32_t h = exec.scene_h;
        detail::build_hzb_cpu(pass1_depth, w, h, exec.curr_hzb_pyramid);
        if (!exec.any_pass2_pending) {
            return drawn;
        }
        const detail::HzbPyramidView curr_hzb{
            .data = exec.curr_hzb_pyramid,
            .width = w,
            .height = h,
            .levels = detail::hzb_mip_levels(w, h),
            .offsets = detail::hzb_level_offsets(w, h),
        };
        for (const std::size_t i : exec.hzb_pass2_ordinary) {
            const detail::MeshDraw& draw = mesh_draws_[i];
            const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
            if (!detail::hzb_aabb_occluded(draw.transform, exec.camera.view_projection, bounds.low,
                                           bounds.high, curr_hzb)) {
                exec.hzb_occluded_ordinary[i] = 0U;
                drawn.push_back(i);
            } else {
                ++stats_.meshes_culled;
            }
        }
        for (SoftwareClusterJob& job : cluster_jobs_) {
            if (job.clusters_pending == 0U || (job.layers & scene.camera_layer_mask) == 0) {
                continue;
            }
            const SoftwareClusterMesh* found = find_cluster_mesh(job.mesh);
            if (found == nullptr) {
                continue;
            }
            const SoftwareClusterMesh& data = *found;
            const auto capacity = static_cast<std::uint32_t>(data.indices.size());
            detail::set_cluster_cull_hzb(
                job.uniforms, 2U, job.transform, exec.camera.view_projection, curr_hzb.width,
                curr_hzb.height, curr_hzb.levels, curr_hzb.offsets, job.vis2_base);
            const detail::ClusterCullOutput res = detail::cull_clusters_pass2(
                data.clusters, data.indices, job.uniforms, curr_hzb, job.scratch, job.out_indices);
            stats_.clusters_drawn += res.clusters_drawn;
            stats_.clusters_culled += res.clusters_culled;
            if (res.vis2_args[0] > 0U) {
                const std::uint32_t cut_counts_at =
                    detail::cluster_cut_counts_at(0U, data.group_count);
                const std::uint32_t pass2_flags_at =
                    detail::cluster_pass2_flags_at(0U, data.group_count, data.cluster_count);
                const auto cut_counts = std::span<const std::uint32_t>(job.scratch)
                                            .subspan(cut_counts_at, data.cluster_count);
                std::vector<std::uint32_t> rescued_indices;
                std::vector<std::uint32_t> rescued_ranks;
                rescued_indices.reserve(res.vis2_args[0]);
                rescued_ranks.reserve(res.vis2_args[0] / 3U);
                std::uint32_t cut_tri_base = 0U;
                for (std::uint32_t c = 0U; c < data.cluster_count; ++c) {
                    const std::uint32_t cut_tris = cut_counts[c] / 3U;
                    if (job.scratch[pass2_flags_at + c] != 0U) {
                        const std::size_t at = std::size_t{c} * detail::kClusterDescWords;
                        const std::uint32_t first = data.clusters[at + 0U];
                        const std::uint32_t count = data.clusters[at + 1U];
                        const std::uint32_t tri_count = count / 3U;
                        if (rescued_indices.size() >= capacity) {
                            break;
                        }
                        const std::uint32_t limit = std::min(
                            count, capacity - static_cast<std::uint32_t>(rescued_indices.size()));
                        for (std::uint32_t k = 0U; k < limit; ++k) {
                            rescued_indices.push_back(data.indices[std::size_t{first} + k]);
                        }
                        const std::uint32_t kept_tris = std::min(tri_count, limit / 3U);
                        for (std::uint32_t t = 0U; t < kept_tris; ++t) {
                            rescued_ranks.push_back(cut_tri_base + t);
                        }
                    }
                    cut_tri_base += cut_tris;
                }
                const std::size_t draw_index = mesh_draws_.size();
                mesh_draws_.push_back(make_cluster_draw(
                    data, rescued_indices, 0U, static_cast<std::uint32_t>(rescued_indices.size()),
                    job, ShadowCasting::Off, job.vis2_mesh_id,
                    static_cast<std::uint32_t>(job.vis_mesh_id), std::move(rescued_ranks)));
                mesh_draw_ordinals_.push_back(job.ordinal);
                exec.hzb_occluded_ordinary.push_back(0U);
                drawn.push_back(draw_index);
            }
        }
        if (!drawn.empty()) {
            rebuild_mesh_order(exec, scene);
        }
        return drawn;
    }

    void merge_hzb_pass2_draws(FrameExec& exec, const Scene3D& scene) {
        if (!exec.pass2_done || exec.pass2_merged) {
            return;
        }
        exec.pass2_merged = true;
        std::vector<bool> drop(mesh_draws_.size(), false);
        bool any_dropped = false;
        for (const SoftwareClusterJob& job : cluster_jobs_) {
            if (job.clusters_pending == 0U) {
                continue;
            }
            const auto vis_it = job.has_vis_draw ? frame_cluster_meshes_.find(job.vis_mesh_id)
                                                 : frame_cluster_meshes_.end();
            const auto vis2_it = frame_cluster_meshes_.find(job.vis2_mesh_id);
            if (vis_it != frame_cluster_meshes_.end() && vis2_it != frame_cluster_meshes_.end()) {
                const std::uint32_t vis_args_at = detail::cluster_vis_args_at(0U);
                const std::uint32_t drawn_vis = job.scratch[vis_args_at];
                const std::uint32_t vis_base = job.uniforms.bases[1];
                SoftwareMesh& vis_mesh = vis_it->second;
                vis_mesh.indices.assign(
                    job.out_indices.begin() + static_cast<std::ptrdiff_t>(vis_base),
                    job.out_indices.begin() + static_cast<std::ptrdiff_t>(vis_base) +
                        static_cast<std::ptrdiff_t>(drawn_vis));
                vis_mesh.ranges = {
                    {.first = 0U, .count = static_cast<std::uint32_t>(vis_mesh.indices.size())}};
                vis_mesh.tri_ranks.clear();
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    if (mesh_draws_[i].mesh == job.vis2_mesh_id) {
                        drop[i] = true;
                        any_dropped = true;
                    }
                }
                frame_cluster_meshes_.erase(vis2_it);
            } else if (vis_it != frame_cluster_meshes_.end()) {
                vis_it->second.tri_ranks.clear();
            } else if (vis2_it != frame_cluster_meshes_.end()) {
                vis2_it->second.tri_ranks.clear();
            }
        }
        if (any_dropped) {
            std::vector<detail::MeshDraw> kept_draws;
            std::vector<std::uint64_t> kept_ordinals;
            std::vector<std::uint8_t> kept_occluded;
            kept_draws.reserve(mesh_draws_.size());
            kept_ordinals.reserve(mesh_draw_ordinals_.size());
            kept_occluded.reserve(exec.hzb_occluded_ordinary.size());
            for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                if (!drop[i]) {
                    kept_draws.push_back(mesh_draws_[i]);
                    kept_ordinals.push_back(mesh_draw_ordinals_[i]);
                    kept_occluded.push_back(
                        i < exec.hzb_occluded_ordinary.size() ? exec.hzb_occluded_ordinary[i] : 0U);
                }
            }
            mesh_draws_.swap(kept_draws);
            mesh_draw_ordinals_.swap(kept_ordinals);
            exec.hzb_occluded_ordinary.swap(kept_occluded);
            rebuild_mesh_order(exec, scene);
        }
    }

    static void update_hzb_history_staged(FrameExec& exec, const Scene3D& scene,
                                          std::span<const float> opaque_depth) {
        if (!exec.hzb_active) {
            return;
        }
        const std::uint32_t w = exec.scene_w;
        const std::uint32_t h = exec.scene_h;
        detail::build_hzb_cpu(opaque_depth, w, h, exec.hzb_staged.pyramid);
        exec.hzb_staged.width = w;
        exec.hzb_staged.height = h;
        exec.hzb_staged.levels = detail::hzb_mip_levels(w, h);
        exec.hzb_staged.offsets = detail::hzb_level_offsets(w, h);
        exec.hzb_staged.prev_jittered_vp = exec.camera.view_projection;
        exec.hzb_staged.origin_revision = scene.hzb_origin_revision;
        exec.hzb_staged.primed = true;
        exec.hzb_updated = true;
    }

    void draw_background_sky_exec(FrameExec& exec, const Scene3D& scene,
                                  std::span<const float> buffer) {
        if (!exec.deferred_sky || !detail::sky_draws(scene)) {
            return;
        }
        const WorldTarget target = exec.active_world_target();
        const detail::SkyUniforms uniforms =
            detail::sky_uniforms(scene, target.width(), target.height(), exec.sky_jitter);
        const Texture* texture = nullptr;
        if (const TextureId id = detail::sky_texture(scene.sky); id != TextureId::None) {
            texture = find(id);
        }
        const auto wf = static_cast<float>(target.width());
        const auto hf = static_cast<float>(target.height());
        for (std::uint32_t y = 0; y < target.height(); ++y) {
            for (std::uint32_t x = 0; x < target.width(); ++x) {
                const std::size_t at = (std::size_t{y} * target.width()) + x;
                if (buffer[at] != 0.0F) {
                    continue;
                }
                const float px = static_cast<float>(x) + 0.5F;
                const float py = static_cast<float>(y) + 0.5F;
                const detail::SkyRay ray = detail::sky_ray(uniforms, px, py);
                const Float4 texel = texture == nullptr
                                         ? Float4{1.0F, 1.0F, 1.0F, 1.0F}
                                         : sample_image(texture->image(), texture->desc.filter,
                                                        true, ray.coords[0], ray.coords[1]);
                target.store(at, detail::shade_sky(uniforms, ray, texel, px, py));
                if (exec.has_fog_sky) {
                    const Float4 sky = target.load(at);
                    const detail::Float3 fogged =
                        detail::fog_sky(exec.maps.fog, exec.fog_size, exec.lights->volumetric_fog,
                                        {px / wf, py / hf}, {sky[0], sky[1], sky[2]});
                    target.store(at, {fogged[0], fogged[1], fogged[2], sky[3]});
                }
            }
        }
    }

    template <typename Shade>
    void draw_some_exec(FrameExec& exec, const Scene3D& scene, std::span<float> buffer, bool opaque,
                        bool transparent, const Shade& shade, std::span<DepthTie> ties = {},
                        bool skip_vis = false, bool depth_write = true, bool equal = false) {
        const WorldTarget target = exec.active_world_target();
        const float tie_far = make_tie_far(scene);
        for (const std::size_t index : exec.order) {
            const detail::MeshDraw& draw = mesh_draws_[index];
            const bool blended = draw.material.transparency == Transparency::Alpha;
            if (draw.shadows == ShadowCasting::ShadowsOnly ||
                (draw.layers & scene.camera_layer_mask) == 0 ||
                (blended ? !transparent : !opaque) ||
                (skip_vis && exec.vis_mesh_to_job.contains(draw.mesh))) {
                continue;
            }
            const DepthTie tie = !ties.empty() ? make_depth_tie(scene, tie_far, index) : DepthTie{};
            draw_mesh(draw, exec.camera, *exec.lights, exec.maps, buffer, target, shade,
                      exec.corners, equal, ties, tie, true, depth_write);
        }
    }

    MeshId active_vis_mesh_id(const SoftwareClusterJob& job) const {
        if (job.has_vis_draw && frame_cluster_meshes_.contains(job.vis_mesh_id)) {
            return job.vis_mesh_id;
        }
        if (job.clusters_pending > 0U && frame_cluster_meshes_.contains(job.vis2_mesh_id)) {
            return job.vis2_mesh_id;
        }
        return MeshId::None;
    }

    void prepare_vis_jobs(FrameExec& exec) {
        exec.prepared_vis_jobs.clear();
        exec.prepared_vis_jobs.reserve(exec.vis_jobs.size());
        for (const std::size_t j : exec.vis_jobs) {
            const SoftwareClusterJob& job = cluster_jobs_[j];
            const MeshId mesh_id = active_vis_mesh_id(job);
            if (mesh_id == MeshId::None) {
                continue;
            }
            const SoftwareMesh& mesh = find_mesh(mesh_id);
            if (mesh.triangles(0).size() < 3) {
                continue;
            }
            PreparedVisJob pv;
            pv.job_id = job.vis_job_id;
            pv.job_index = j;
            pv.mesh = &mesh;
            pv.shader = MeshShader{.material = &job.material,
                                   .surface = surface_uniforms(job.material, job.layers),
                                   .scene = exec.lights.get(),
                                   .maps = &exec.maps};
            const std::array<MaterialTexture, detail::kMeshTextures> slots =
                detail::mesh_texture_slots(job.material);
            for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
                pv.shader.slots.at(slot) = bound(slots.at(slot).texture, slots.at(slot).repeat);
            }
            if ((pv.shader.surface.options[0] & detail::kMeshLightmap) != 0) {
                if (const Texture* found = find(job.material.lightmap.texture); found != nullptr) {
                    pv.shader.lightmap = &found->floats;
                }
            }
            if (pv.shader.surface.voxel_gi[0] > 0.0F) {
                pv.shader.voxel_gi = pv.shader.slots[5].level0();
            }
            const detail::MeshInstanceUniforms instance =
                detail::mesh_instance_uniforms(job.transform, job.material, job.previous);
            const std::vector<Vertex3D>& mesh_vertices = mesh.vertex_list();
            pv.corners.reserve(mesh_vertices.size());
            for (const Vertex3D& vertex : mesh_vertices) {
                pv.corners.push_back(
                    detail::mesh_vertex(exec.camera, instance, vertex, vertex.position));
            }
            exec.prepared_vis_jobs.push_back(std::move(pv));
        }
        if (!exec.vis_stats_counted) {
            exec.vis_stats_counted = true;
            stats_.visibility_draws += exec.prepared_vis_jobs.size();
        }
    }

    static const PreparedVisJob* find_prepared_vis_job(const FrameExec& exec,
                                                       std::uint32_t job_id) {
        for (const PreparedVisJob& pv : exec.prepared_vis_jobs) {
            if (pv.job_id == job_id) {
                return &pv;
            }
        }
        return nullptr;
    }

    void build_vis_corners(const detail::MeshCameraUniforms& camera, const detail::MeshDraw& draw,
                           const SoftwareMesh& mesh, std::vector<ClipVertex>& out_corners) const {
        const detail::MeshInstanceUniforms instance =
            detail::mesh_instance_uniforms(draw.transform, draw.material, draw.previous);
        const std::vector<Vertex3D>& mesh_vertices = mesh.vertex_list();
        out_corners.clear();
        out_corners.reserve(mesh_vertices.size());
        for (const Vertex3D& vertex : mesh_vertices) {
            const detail::MeshCorner corner =
                detail::mesh_vertex(camera, instance, vertex, vertex.position);
            ClipVertex& out = out_corners.emplace_back();
            out.clip = corner.clip;
            std::size_t at = put_corner_varyings(out, corner);
            const auto put = [&](std::span<const float> values) {
                for (const float value : values) {
                    out.varying.at(at++) = value;
                }
            };
            put(corner.motion_clip);
            put(corner.previous_clip);
            put(vertex.position);
        }
    }

    void rasterize_vis_jobs(FrameExec& exec, const Scene3D& scene, std::span<float> buffer,
                            std::span<DepthTie> ties) {
        const std::uint32_t width = exec.scene_w;
        const std::uint32_t height = exec.scene_h;
        const std::size_t pixels = exec.render_pixels;
        const float tie_far = make_tie_far(scene);
        const auto run_scalar_all = [&]() {
            std::vector<ClipVertex> vis_corners;
            for (const std::size_t index : exec.order) {
                const detail::MeshDraw& draw = mesh_draws_[index];
                const auto it = exec.vis_mesh_to_job.find(draw.mesh);
                if (it == exec.vis_mesh_to_job.end()) {
                    continue;
                }
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    (draw.layers & scene.camera_layer_mask) == 0) {
                    continue;
                }
                const SoftwareClusterJob& job = cluster_jobs_[it->second];
                const SoftwareMesh& mesh = find_mesh(draw.mesh);
                build_vis_corners(exec.camera, draw, mesh, vis_corners);
                const DepthTie tie =
                    !ties.empty() ? make_depth_tie(scene, tie_far, index) : DepthTie{};
                MeshRaster raster{.depth = buffer,
                                  .stride = width,
                                  .viewport = {.width = width, .height = height},
                                  .cull = draw.material.cull,
                                  .game = nullptr,
                                  .equal = false,
                                  .depth_test = true,
                                  .depth_write = true,
                                  .depth_compare = DepthCompare::Less,
                                  .hash_scale = 0.0F,
                                  .ties = ties,
                                  .draw_tie = tie};
                std::uint32_t current_tri = 0;
                const auto write_vis = [&](const MeshFragment&, std::size_t at) {
                    exec.vis_buffer[at] = {job.vis_job_id, current_tri};
                    return true;
                };
                const std::span<const std::uint32_t> triangles = mesh.triangles(0);
                for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
                    const std::size_t tri = i / 3;
                    current_tri = static_cast<std::uint32_t>(tri);
                    raster.draw_tie.primitive = tri < mesh.tri_ranks.size()
                                                    ? mesh.tri_ranks[tri]
                                                    : static_cast<std::uint32_t>(tri);
                    clip_and_draw({vis_corners[triangles[i]], vis_corners[triangles[i + 1]],
                                   vis_corners[triangles[i + 2]]},
                                  raster, write_vis);
                }
            }
        };

#ifdef SLASH_RENDER_TEST_HOOKS
        const bool small_triangles_allowed = !detail::small_triangles_disabled_for_test();
#else
        const bool small_triangles_allowed = true;
#endif
        const bool clustered = scene.method == RenderMethod::ForwardPlus;
        const bool viewport_ok =
            width > 0U && height > 0U && width <= detail::kSmallTriangleMaxViewportExtent &&
            height <= detail::kSmallTriangleMaxViewportExtent && pixels > 0U &&
            pixels <= kSmallTriangleMaxSoftwarePixels &&
            pixels <= std::numeric_limits<std::size_t>::max() / sizeof(std::uint64_t);
        if (!small_triangles_allowed || !clustered || !viewport_ok || ties.empty()) {
            run_scalar_all();
            return;
        }

        const auto has_monotonic_ranks = [](std::span<const std::uint32_t> ranks,
                                            std::uint32_t tri_count) noexcept {
            if (ranks.empty()) {
                return true;
            }
            for (std::uint32_t tri = 1U; tri < tri_count; ++tri) {
                const std::uint32_t prev = (tri - 1U) < ranks.size() ? ranks[tri - 1U] : tri - 1U;
                const std::uint32_t curr = tri < ranks.size() ? ranks[tri] : tri;
                if (!(prev < curr)) {
                    return false;
                }
            }
            return true;
        };

        struct VisDrawEntry {
            std::size_t draw_index = 0;
            std::uint32_t job_id = 0;
            const SoftwareMesh* mesh = nullptr;
            DepthTie tie{};
            std::uint32_t tri_count = 0;
            bool monotonic_ranks = true;
            bool used_small_triangles = false;
        };
        std::vector<VisDrawEntry> entries;
        bool tie_ok = true;
        std::uint32_t max_triangles_per_job = 0U;
        for (const std::size_t index : exec.order) {
            const detail::MeshDraw& draw = mesh_draws_[index];
            const auto it = exec.vis_mesh_to_job.find(draw.mesh);
            if (it == exec.vis_mesh_to_job.end()) {
                continue;
            }
            if (draw.shadows == ShadowCasting::ShadowsOnly ||
                (draw.layers & scene.camera_layer_mask) == 0) {
                continue;
            }
            const SoftwareMesh& mesh = find_mesh(draw.mesh);
            const std::size_t tri_count = mesh.triangles(0).size() / 3U;
            if (tri_count == 0U) {
                continue;
            }
            if (tri_count > std::numeric_limits<std::uint32_t>::max()) {
                tie_ok = false;
                break;
            }
            const DepthTie tie = make_depth_tie(scene, tie_far, index);
            if (!tie.valid || !std::isfinite(tie.depth)) {
                tie_ok = false;
                break;
            }
            const auto tri_count_u32 = static_cast<std::uint32_t>(tri_count);
            max_triangles_per_job = std::max(max_triangles_per_job, tri_count_u32);
            entries.push_back(
                VisDrawEntry{.draw_index = index,
                             .job_id = cluster_jobs_[it->second].vis_job_id,
                             .mesh = &mesh,
                             .tie = tie,
                             .tri_count = tri_count_u32,
                             .monotonic_ranks = has_monotonic_ranks(mesh.tri_ranks, tri_count_u32),
                             .used_small_triangles = false});
        }
        if (!tie_ok || entries.size() > std::numeric_limits<std::uint32_t>::max()) {
            run_scalar_all();
            return;
        }
        if (entries.empty()) {
            return;
        }
        std::sort(entries.begin(), entries.end(), [](const VisDrawEntry& a, const VisDrawEntry& b) {
            return tie_group_before(a.tie, b.tie);
        });
        for (std::size_t i = 1U; i < entries.size(); ++i) {
            if (!tie_group_before(entries[i - 1U].tie, entries[i].tie)) {
                tie_ok = false;
                break;
            }
        }
        const detail::SmallTriangleRankLayout rank_layout = detail::make_small_triangle_rank_layout(
            static_cast<std::uint32_t>(entries.size()), max_triangles_per_job);
        if (!tie_ok || !rank_layout.valid) {
            run_scalar_all();
            return;
        }

        std::vector<std::uint64_t> compute_keys;
        std::vector<ClipVertex> vis_corners;
        for (std::size_t entry_idx = 0U; entry_idx < entries.size(); ++entry_idx) {
            VisDrawEntry& entry = entries[entry_idx];
            const detail::MeshDraw& draw = mesh_draws_[entry.draw_index];
            build_vis_corners(exec.camera, draw, *entry.mesh, vis_corners);
            MeshRaster raster{.depth = buffer,
                              .stride = width,
                              .viewport = {.width = width, .height = height},
                              .cull = draw.material.cull,
                              .game = nullptr,
                              .equal = false,
                              .depth_test = true,
                              .depth_write = true,
                              .depth_compare = DepthCompare::Less,
                              .hash_scale = 0.0F,
                              .ties = ties,
                              .draw_tie = entry.tie};
            std::uint32_t current_tri = 0U;
            const auto write_vis = [&](const MeshFragment&, std::size_t at) {
                exec.vis_buffer[at] = {entry.job_id, current_tri};
                return true;
            };
            const std::span<const std::uint32_t> triangles = entry.mesh->triangles(0);
            const auto draw_scalar_tri = [&](std::uint32_t tri, std::size_t base) {
                current_tri = tri;
                raster.draw_tie.primitive =
                    tri < entry.mesh->tri_ranks.size() ? entry.mesh->tri_ranks[tri] : tri;
                clip_and_draw({vis_corners[triangles[base]], vis_corners[triangles[base + 1U]],
                               vis_corners[triangles[base + 2U]]},
                              raster, write_vis);
            };
            const auto draw_pos_plus_1 = static_cast<std::uint32_t>(entry_idx + 1U);
            for (std::uint32_t tri = 0U; tri < entry.tri_count; ++tri) {
                const std::size_t base = std::size_t{tri} * 3U;
                if (!entry.monotonic_ranks) {
                    draw_scalar_tri(tri, base);
                    continue;
                }
                const std::array<Float4, 3> clip{vis_corners[triangles[base]].clip,
                                                 vis_corners[triangles[base + 1U]].clip,
                                                 vis_corners[triangles[base + 2U]].clip};
                const detail::SmallTriangleSetup setup =
                    detail::classify_small_triangle(clip, width, height, draw.material.cull);
                if (setup.eligible && setup.status == detail::SmallTriangleStatus::Culled) {
                    continue;
                }
                if (!setup.eligible || setup.status != detail::SmallTriangleStatus::Eligible) {
                    draw_scalar_tri(tri, base);
                    continue;
                }
                const detail::SmallTriangleHits hits = detail::rasterize_small_triangle(setup);
                if (hits.count == 0U) {
                    continue;
                }
                bool all_keys_valid = true;
                for (const detail::SmallTriangleHit& hit : hits.span()) {
                    if (detail::encode_small_triangle_key(hit.depth, 0U) ==
                        detail::kSmallTriangleEmptyKey) {
                        all_keys_valid = false;
                        break;
                    }
                }
                const std::optional<std::uint32_t> packed_rank =
                    all_keys_valid
                        ? detail::pack_small_triangle_rank(rank_layout, draw_pos_plus_1, tri)
                        : std::nullopt;
                if (!packed_rank.has_value()) {
                    draw_scalar_tri(tri, base);
                    continue;
                }
                if (compute_keys.empty()) {
                    compute_keys.assign(pixels, detail::kSmallTriangleEmptyKey);
                }
                for (const detail::SmallTriangleHit& hit : hits.span()) {
                    const std::size_t at = (std::size_t{hit.y} * width) + hit.x;
                    (void)detail::update_small_triangle_key(compute_keys[at], hit.depth,
                                                            *packed_rank);
                }
                entry.used_small_triangles = true;
            }
        }

        if (compute_keys.empty()) {
            return;
        }
        if (exec.small_tri_counted_jobs.empty()) {
            exec.small_tri_counted_jobs.assign(exec.vis_jobs.size(), 0U);
        }
        for (const VisDrawEntry& entry : entries) {
            if (entry.used_small_triangles && entry.job_id > 0U &&
                entry.job_id <= exec.small_tri_counted_jobs.size() &&
                exec.small_tri_counted_jobs[entry.job_id - 1U] == 0U) {
                exec.small_tri_counted_jobs[entry.job_id - 1U] = 1U;
                ++stats_.small_triangle_draws;
            }
        }

        for (std::size_t at = 0U; at < pixels; ++at) {
            const std::uint64_t key = compute_keys[at];
            if (key == detail::kSmallTriangleEmptyKey) {
                continue;
            }
            const detail::SmallTriangleDecodedKey decoded = detail::decode_small_triangle_key(key);
            if (!decoded.valid) {
                continue;
            }
            const std::optional<detail::SmallTriangleRankId> rank_id =
                detail::unpack_small_triangle_rank(rank_layout, decoded.rank);
            if (!rank_id.has_value() || rank_id->job_id_plus_1 == 0U ||
                rank_id->job_id_plus_1 > entries.size()) {
                continue;
            }
            const VisDrawEntry& entry = entries[rank_id->job_id_plus_1 - 1U];
            const std::uint32_t compact_tri = rank_id->triangle_index;
            if (!entry.monotonic_ranks || compact_tri >= entry.tri_count) {
                continue;
            }
            DepthTie winner_tie = entry.tie;
            winner_tie.primitive = compact_tri < entry.mesh->tri_ranks.size()
                                       ? entry.mesh->tri_ranks[compact_tri]
                                       : compact_tri;
            const bool accept =
                decoded.depth > buffer[at] ||
                (winner_tie.valid && ties[at].valid && decoded.depth == buffer[at] &&
                 depth_tie_before(winner_tie, ties[at]));
            if (accept) {
                buffer[at] = decoded.depth;
                ties[at] = winner_tie;
                exec.vis_buffer[at] = {entry.job_id, compact_tri};
            }
        }
    }

    static bool decode_vis_pixel(const FrameExec& exec, const PreparedVisJob& pv,
                                 std::uint32_t tri_id, std::uint32_t px, std::uint32_t py,
                                 detail::MeshPixel& out_pixel, Float4* out_motion_clip = nullptr,
                                 Float4* out_prev_clip = nullptr) {
        const std::span<const std::uint32_t> tris = pv.mesh->triangles(0);
        const std::size_t base = std::size_t{tri_id} * 3U;
        if (base + 2U >= tris.size()) {
            return false;
        }
        const detail::MeshCorner& k0 = pv.corners[tris[base]];
        const detail::MeshCorner& k1 = pv.corners[tris[base + 1U]];
        const detail::MeshCorner& k2 = pv.corners[tris[base + 2U]];
        const float inv_w = 1.0F / static_cast<float>(exec.scene_w);
        const float inv_h = 1.0F / static_cast<float>(exec.scene_h);
        const detail::VisBarycentrics bary =
            detail::eval_vis_barycentrics(k0.clip, k1.clip, k2.clip, static_cast<float>(px) + 0.5F,
                                          static_cast<float>(py) + 0.5F, inv_w, inv_h);
        if (!bary.valid) {
            return false;
        }
        const auto interp3 = [&](const detail::Float3& a, const detail::Float3& b,
                                 const detail::Float3& c) -> detail::Float3 {
            return {(a[0] * bary.b[0]) + (b[0] * bary.b[1]) + (c[0] * bary.b[2]),
                    (a[1] * bary.b[0]) + (b[1] * bary.b[1]) + (c[1] * bary.b[2]),
                    (a[2] * bary.b[0]) + (b[2] * bary.b[1]) + (c[2] * bary.b[2])};
        };
        const auto interp4 = [&](const Float4& a, const Float4& b, const Float4& c) -> Float4 {
            return {(a[0] * bary.b[0]) + (b[0] * bary.b[1]) + (c[0] * bary.b[2]),
                    (a[1] * bary.b[0]) + (b[1] * bary.b[1]) + (c[1] * bary.b[2]),
                    (a[2] * bary.b[0]) + (b[2] * bary.b[1]) + (c[2] * bary.b[2]),
                    (a[3] * bary.b[0]) + (b[3] * bary.b[1]) + (c[3] * bary.b[2])};
        };
        const std::array<float, 2> uv{
            (k0.uv[0] * bary.b[0]) + (k1.uv[0] * bary.b[1]) + (k2.uv[0] * bary.b[2]),
            (k0.uv[1] * bary.b[0]) + (k1.uv[1] * bary.b[1]) + (k2.uv[1] * bary.b[2])};
        const std::array<float, 2> uv2{
            (k0.uv2[0] * bary.b[0]) + (k1.uv2[0] * bary.b[1]) + (k2.uv2[0] * bary.b[2]),
            (k0.uv2[1] * bary.b[0]) + (k1.uv2[1] * bary.b[1]) + (k2.uv2[1] * bary.b[2])};
        const float dudx =
            (k0.uv[0] * bary.db_dx[0]) + (k1.uv[0] * bary.db_dx[1]) + (k2.uv[0] * bary.db_dx[2]);
        const float dvdx =
            (k0.uv[1] * bary.db_dx[0]) + (k1.uv[1] * bary.db_dx[1]) + (k2.uv[1] * bary.db_dx[2]);
        const float dudy =
            (k0.uv[0] * bary.db_dy[0]) + (k1.uv[0] * bary.db_dy[1]) + (k2.uv[0] * bary.db_dy[2]);
        const float dvdy =
            (k0.uv[1] * bary.db_dy[0]) + (k1.uv[1] * bary.db_dy[1]) + (k2.uv[1] * bary.db_dy[2]);
        out_pixel = detail::MeshPixel{.x = px,
                                      .y = py,
                                      .world = interp3(k0.world, k1.world, k2.world),
                                      .normal = interp3(k0.normal, k1.normal, k2.normal),
                                      .tangent = interp3(k0.tangent, k1.tangent, k2.tangent),
                                      .binormal = interp3(k0.binormal, k1.binormal, k2.binormal),
                                      .color = interp4(k0.color, k1.color, k2.color),
                                      .uv = uv,
                                      .front = bary.front};
        for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
            if (!detail::mesh_texture_needed(pv.shader.surface, slot)) {
                continue;
            }
            const std::array<float, 2> slot_uv =
                detail::mesh_texture_uv(pv.shader.surface, slot, uv);
            out_pixel.texels.at(slot) =
                pv.shader.slots.at(slot).sample(slot_uv[0], slot_uv[1], dudx, dvdx, dudy, dvdy);
        }
        if (pv.shader.lightmap != nullptr) {
            out_pixel.lightmap =
                detail::lightmap_light(pv.shader.surface, *pv.shader.lightmap, uv2);
        }
        out_pixel.voxel_gi = pv.shader.voxel_gi;
        if (out_motion_clip != nullptr) {
            *out_motion_clip = interp4(k0.motion_clip, k1.motion_clip, k2.motion_clip);
        }
        if (out_prev_clip != nullptr) {
            *out_prev_clip = interp4(k0.previous_clip, k1.previous_clip, k2.previous_clip);
        }
        return true;
    }

    static void shade_vis_material(FrameExec& exec) {
        if (!exec.any_vis_jobs) {
            return;
        }
        const WorldTarget target = exec.active_world_target();
        const std::uint32_t w = exec.scene_w;
        const std::size_t pixels = exec.render_pixels;
        for (const PreparedVisJob& pv : exec.prepared_vis_jobs) {
            for (std::size_t at = 0; at < pixels; ++at) {
                if (exec.vis_buffer[at][0] != pv.job_id) {
                    continue;
                }
                const auto px = static_cast<std::uint32_t>(at % w);
                const auto py = static_cast<std::uint32_t>(at / w);
                detail::MeshPixel pixel;
                if (!decode_vis_pixel(exec, pv, exec.vis_buffer[at][1], px, py, pixel)) {
                    continue;
                }
                const auto color =
                    detail::shade_mesh(pv.shader.surface, *pv.shader.scene, *pv.shader.maps, pixel);
                if (color) {
                    write_mesh_pixel(*pv.shader.material, false, *color, target, at);
                }
            }
        }
    }

    template <typename Shade>
    void run_color_opaque_vis(FrameExec& exec, const Scene3D& scene, std::span<float> buffer,
                              const Shade& shade_color) {
        exec.color_ties.assign(exec.render_pixels, DepthTie{});
        if (exec.vis_buffer_resolved) {
            for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                if (exec.vis_buffer[at][0] == 0U) {
                    continue;
                }
                if (exec.prepass_depth[at] > buffer[at]) {
                    buffer[at] = exec.prepass_depth[at];
                    exec.color_ties[at] = exec.prepass_ties[at];
                } else {
                    exec.vis_buffer[at] = {0U, 0U};
                }
            }
            draw_some_exec(exec, scene, buffer, true, false, shade_color, exec.color_ties, true);
            shade_vis_material(exec);
            return;
        }
        exec.vis_buffer.assign(exec.render_pixels, {0U, 0U});
        draw_some_exec(exec, scene, buffer, true, false, shade_color, exec.color_ties, true);
        rasterize_vis_jobs(exec, scene, buffer, exec.color_ties);
        prepare_vis_jobs(exec);
        shade_vis_material(exec);
    }

    bool shade_color_pixel(FrameExec& exec, const MeshShader& shader, const MeshFragment& fragment,
                           std::size_t at) const {
        const WorldTarget target = exec.active_world_target();
        const std::uint32_t target_w = target.width();
        if (target_w == 0U) {
            return false;
        }
        const Material3D& material = *shader.material;
        const bool blended = material.transparency == Transparency::Alpha;
        const auto color = shade_mesh_pixel(
            shader, fragment,
            {static_cast<std::uint32_t>(at % target_w), static_cast<std::uint32_t>(at / target_w)});
        if (!color) {
            return false;
        }
        write_mesh_pixel(material, blended, *color, target, at);
        return !blended;
    }

    void ensure_path_scene(FrameExec& exec, const Scene3D& scene) {
        if (exec.rays_built) {
            return;
        }
        exec.rays_built = true;
        const std::vector<detail::PathMesh> meshes = path_meshes();
        exec.paths = detail::build_path_scene(scene, meshes, exec.scene_w, exec.scene_h,
                                              detail::forward_clear(frame_.clear));
        apply_path_srgb(exec.paths, meshes);
        exec.path_bindings.slots.clear();
        exec.path_bindings.sky_texture = {};
        exec.path_bindings.radiance_texture = {};
        bind_path_textures(scene, exec.path_bindings);
        exec.ray_frame = detail::ray_shadow_frame(scene, exec.camera.view_projection, exec.scene_w,
                                                  exec.scene_h);
    }

    bool shade_prepass_pixel(FrameExec& exec, const MeshShader& shader,
                             const MeshFragment& fragment, std::size_t at) const {
        const detail::MeshPixel pixel = mesh_pixel(shader, fragment,
                                                   {static_cast<std::uint32_t>(at % exec.scene_w),
                                                    static_cast<std::uint32_t>(at / exec.scene_w)});
        const std::optional<Float4> value =
            detail::mesh_normal_roughness(shader.surface, *shader.scene, pixel);
        if (!value) {
            return false;
        }
        for (std::size_t c = 0; c < 4; ++c) {
            exec.normals.values[(at * 4) + c] =
                static_cast<float>(std::lround(std::clamp(value->at(c), 0.0F, 1.0F) * 255.0F)) /
                255.0F;
        }
        if (exec.motion) {
            const auto varying = [&](std::size_t k) {
                return fragment.varying(kMotionVaryings + k);
            };
            const std::array<float, 2> moved =
                detail::motion_vector({varying(0), varying(1), varying(2), varying(3)},
                                      {varying(4), varying(5), varying(6), varying(7)});
            exec.velocity[at * 2] = detail::round_half(moved[0]);
            exec.velocity[(at * 2) + 1] = detail::round_half(moved[1]);
        }
        return true;
    }

    void run_prepass_pass1_exec(FrameExec& exec, const Scene3D& scene) {
        init_mesh_exec(exec, scene);
        exec.prepass_ran = true;
        exec.prepass_depth.assign(exec.render_pixels, 0.0F);
        if (exec.motion) {
            exec.velocity.assign(exec.render_pixels * 2, exec.fsr2 ? detail::kInvalidMotion : 0.0F);
        }
        exec.normals.values.assign(exec.render_pixels * 4, 0.0F);
        const auto shade_prepass = [this, &exec](const MeshShader& shader,
                                                 const MeshFragment& fragment, std::size_t at) {
            return shade_prepass_pixel(exec, shader, fragment, at);
        };
        if (exec.any_pass2_pending || exec.any_vis_jobs) {
            exec.prepass_ties.resize(exec.render_pixels);
        }
        if (exec.any_vis_jobs) {
            exec.vis_buffer.assign(exec.render_pixels, {0U, 0U});
            draw_some_exec(exec, scene, exec.prepass_depth, true, false, shade_prepass,
                           exec.prepass_ties, true);
            rasterize_vis_jobs(exec, scene, exec.prepass_depth, exec.prepass_ties);
        } else {
            draw_some_exec(exec, scene, exec.prepass_depth, true, false, shade_prepass,
                           exec.prepass_ties);
        }
    }

    void run_prepass_replay_exec(FrameExec& exec, const Scene3D& scene) {
        const auto shade_prepass = [this, &exec](const MeshShader& shader,
                                                 const MeshFragment& fragment, std::size_t at) {
            return shade_prepass_pixel(exec, shader, fragment, at);
        };
        if (exec.any_vis_jobs) {
            if (!exec.pass2_draws.empty()) {
                merge_hzb_pass2_draws(exec, scene);
                std::fill(exec.prepass_depth.begin(), exec.prepass_depth.end(), 0.0F);
                std::fill(exec.normals.values.begin(), exec.normals.values.end(), 0.0F);
                if (exec.motion) {
                    std::fill(exec.velocity.begin(), exec.velocity.end(),
                              exec.fsr2 ? detail::kInvalidMotion : 0.0F);
                }
                std::fill(exec.prepass_ties.begin(), exec.prepass_ties.end(), DepthTie{});
                std::fill(exec.vis_buffer.begin(), exec.vis_buffer.end(),
                          std::array<std::uint32_t, 2>{0U, 0U});
                draw_some_exec(exec, scene, exec.prepass_depth, true, false, shade_prepass,
                               exec.prepass_ties, true);
                rasterize_vis_jobs(exec, scene, exec.prepass_depth, exec.prepass_ties);
            } else {
                merge_hzb_pass2_draws(exec, scene);
            }
        } else {
            const WorldTarget target = exec.active_world_target();
            const float tie_far = make_tie_far(scene);
            for (const std::size_t index : exec.pass2_draws) {
                if ((mesh_draws_[index].layers & scene.camera_layer_mask) == 0) {
                    continue;
                }
                const DepthTie tie =
                    !exec.prepass_ties.empty() ? make_depth_tie(scene, tie_far, index) : DepthTie{};
                draw_mesh(mesh_draws_[index], exec.camera, *exec.lights, exec.maps,
                          exec.prepass_depth, target, shade_prepass, exec.corners, false,
                          exec.prepass_ties, tie);
            }
            merge_hzb_pass2_draws(exec, scene);
        }
    }

    void finish_prepass_resolve_exec(FrameExec& exec, const Scene3D& scene) {
        if (exec.any_vis_jobs) {
            prepare_vis_jobs(exec);
            const std::uint32_t w = exec.scene_w;
            for (const PreparedVisJob& pv : exec.prepared_vis_jobs) {
                for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                    if (exec.vis_buffer[at][0] != pv.job_id) {
                        continue;
                    }
                    detail::MeshPixel pixel;
                    Float4 motion_clip{};
                    Float4 previous_clip{};
                    if (!decode_vis_pixel(exec, pv, exec.vis_buffer[at][1],
                                          static_cast<std::uint32_t>(at % w),
                                          static_cast<std::uint32_t>(at / w), pixel,
                                          exec.motion ? &motion_clip : nullptr,
                                          exec.motion ? &previous_clip : nullptr)) {
                        continue;
                    }
                    const std::optional<Float4> value =
                        detail::mesh_normal_roughness(pv.shader.surface, *pv.shader.scene, pixel);
                    if (!value) {
                        continue;
                    }
                    const Float4 normal = *value;
                    for (std::size_t c = 0; c < 4; ++c) {
                        exec.normals.values[(at * 4) + c] =
                            static_cast<float>(
                                std::lround(std::clamp(normal.at(c), 0.0F, 1.0F) * 255.0F)) /
                            255.0F;
                    }
                    if (exec.motion) {
                        const std::array<float, 2> moved =
                            detail::motion_vector(motion_clip, previous_clip);
                        exec.velocity[at * 2] = detail::round_half(moved[0]);
                        exec.velocity[(at * 2) + 1] = detail::round_half(moved[1]);
                    }
                }
            }
            exec.vis_buffer_resolved = true;
        }
        if (exec.has_blur) {
            exec.blur_motion_staged = exec.velocity;
        }
        if (exec.has_gen) {
            const Mat4 previous = exec.gen_was_primed ? exec.gen_prev_vp : exec.view_projection;
            exec.gen_staged.prepared = detail::prepare_frame_generation(
                {.width = exec.scene_w,
                 .height = exec.scene_h,
                 .depth = exec.prepass_depth,
                 .motion = exec.velocity,
                 .reprojection = detail::reprojection(exec.view_projection, previous),
                 .camera = detail::frame_generation_camera(scene.projection)},
                exec.display_w, exec.display_h);
            exec.gen_staged.prepared_now = true;
            if (!scene.frame_generator.empty()) {
                exec.gen_staged.kept_width = exec.scene_w;
                exec.gen_staged.kept_height = exec.scene_h;
                exec.gen_staged.kept_depth = exec.prepass_depth;
                exec.gen_staged.kept_motion = exec.velocity;
                exec.gen_staged.kept_now = true;
            }
            exec.gen_updated = true;
        }
    }

    void run_trace_rays_exec(FrameExec& exec, const Scene3D& scene) {
        ensure_path_scene(exec, scene);
        if (!exec.traced_lights.empty()) {
            exec.ray_shadows = detail::run_ray_shadows(
                exec.paths, &exec.path_bindings, exec.traced_lights, exec.ray_frame,
                exec.prepass_depth, exec.normals.values, pool_);
            exec.maps.ray_shadows = exec.ray_shadows;
            exec.maps.ao_width = exec.scene_w;
            exec.lights->screen[2] = 1.0F;
        }
        if (exec.ray_occlusion_opt) {
            exec.ao.values = detail::run_ray_occlusion(
                exec.paths, &exec.path_bindings, *exec.ray_occlusion_opt, exec.ray_frame,
                exec.prepass_depth, exec.normals.values, pool_);
        }
        if (exec.ray_reflection_opt) {
            exec.ray_reflections = detail::run_ray_reflections(
                exec.paths, exec.path_bindings, *exec.ray_reflection_opt, exec.ray_frame,
                exec.prepass_depth, exec.normals.values, pool_);
        }
        const std::optional<DenoiserInfo> denoiser =
            !exec.capture ? choose_denoiser(scene.ray_tracing.denoiser, *this) : std::nullopt;
        if (exec.ray_gi_opt) {
            exec.ray_light = detail::run_ray_gi(exec.paths, exec.path_bindings, *exec.ray_gi_opt,
                                                exec.ray_frame, exec.prepass_depth,
                                                exec.normals.values, pool_, !denoiser.has_value());
            exec.maps.gi = exec.ray_light;
            exec.maps.ao_width = exec.scene_w;
            exec.lights->screen[3] = 1.0F;
        }
        if (denoiser && (!exec.traced_lights.empty() || exec.ray_occlusion_opt ||
                         exec.ray_reflection_opt || exec.ray_gi_opt)) {
            const auto pass = [](std::vector<float>& values, bool traces, std::size_t stride,
                                 std::size_t first, std::size_t channels) {
                return traces ? NoisyPass{.values = &values,
                                          .stride = stride,
                                          .first = first,
                                          .channels = channels}
                              : NoisyPass{};
            };
            const std::array<NoisyPass, 5> passes{
                pass(exec.ray_shadows, !exec.traced_lights.empty(), kMaxRayShadowLights, 0, 4),
                pass(exec.ray_shadows, !exec.traced_lights.empty(), kMaxRayShadowLights, 4, 4),
                pass(exec.ao.values, exec.ray_occlusion_opt.has_value(), 1, 0, 1),
                pass(exec.ray_reflections, exec.ray_reflection_opt.has_value(), 4, 0, 4),
                pass(exec.ray_light, exec.ray_gi_opt.has_value(), 3, 0, 3)};
            denoise_rays(*denoiser, scene, exec.scene_w, exec.scene_h,
                         {.depth = exec.prepass_depth,
                          .normals = exec.normals.values,
                          .motion = exec.motion ? std::span<const float>(exec.velocity)
                                                : std::span<const float>{}},
                         passes);
        }
        if (exec.ray_occlusion_opt) {
            exec.maps.ao = exec.ao.values;
            exec.maps.ao_width = exec.scene_w;
        }
        if (exec.ray_reflection_opt) {
            exec.maps.ssr = exec.ray_reflections;
            exec.maps.ao_width = exec.scene_w;
        }
        if (exec.many_lights_opt) {
            exec.restir = detail::run_restir(restir_state(frame_.target), *exec.many_lights_opt,
                                             scene, exec.clusters, exec.camera.view_projection,
                                             exec.paths, &exec.path_bindings, exec.ray_frame,
                                             exec.prepass_depth, exec.normals.values, pool_);
            exec.maps.restir = exec.restir;
            exec.maps.restir_samples = exec.many_lights_opt->samples;
            exec.maps.ao_width = exec.scene_w;
        }
    }

    void run_sdfgi_exec(FrameExec& exec, const Scene3D& scene) {
        ensure_path_scene(exec, scene);
        detail::SdfgiState& state = sdfgi_state(frame_.target);
        const detail::Float3 eye{exec.lights->camera[0], exec.lights->camera[1],
                                 exec.lights->camera[2]};
        detail::update_sdfgi(state, scene, eye, exec.paths, exec.path_bindings, pool_);
        exec.sdfgi_light = detail::run_sdfgi(state, eye, exec.ray_frame, exec.prepass_depth,
                                             exec.normals.values, pool_);
        exec.maps.sdfgi = exec.sdfgi_light;
        exec.maps.ao_width = exec.scene_w;
    }

    void add_ssao_graph_passes(FrameExec& exec, const Scene3D& scene,
                               detail::GraphResource prepass_depth_res,
                               detail::GraphResource prepass_normals_res,
                               detail::GraphResource screen_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        const detail::SsaoPlan plan =
            detail::ssao_plan(scene.ssao.settings, exec.scene_w, exec.scene_h);
        std::array<GraphResource, detail::kSsaoTextures> made{};
        made.fill(kNoRes);
        for (std::uint32_t i = 0; i < detail::kSsaoTextures; ++i) {
            const detail::PostSize sz = plan.sizes.at(i);
            if (sz.width != 0 && i != detail::kSsaoFinal) {
                made.at(i) = exec.graph.transient("ssao " + std::to_string(i),
                                                  sw_color_shape(sw_ssao_format(i), sz));
            }
        }
        made.at(detail::kSsaoFinal) = screen_res;
        std::array<bool, detail::kSsaoTextures> written{};
        for (const detail::SsaoStep& step : plan.steps) {
            std::vector<GraphResource> reads;
            for (const std::uint32_t idx : step.slots) {
                GraphResource r = kNoRes;
                if (idx == detail::kSsaoDepthBuffer) {
                    r = prepass_depth_res;
                } else if (idx == detail::kSsaoNormals) {
                    r = prepass_normals_res;
                } else if (idx < detail::kSsaoTextures && written.at(idx)) {
                    r = made.at(idx);
                }
                if (r != kNoRes && std::ranges::find(reads, r) == reads.end()) {
                    reads.push_back(r);
                }
            }
            written.at(step.target) = true;
            const bool is_final = step.target == detail::kSsaoFinal;
            exec.graph.add_pass({.name = "ssao " + std::string(detail::ssao_pass_name(step.pass)),
                                 .kind = GraphPassKind::Render,
                                 .reads = std::move(reads),
                                 .writes = {made.at(step.target)}},
                                [&exec, &scene, is_final](const detail::GraphContext&) {
                                    if (!is_final) {
                                        return;
                                    }
                                    exec.ao = detail::run_ssao(
                                        scene.ssao, scene.projection, exec.scene_w, exec.scene_h,
                                        {.depth = exec.prepass_depth, .normals = &exec.normals});
                                    exec.maps.ao = exec.ao.values;
                                    exec.maps.ao_width = exec.scene_w;
                                });
        }
    }

    void add_ssr_graph_passes(FrameExec& exec, const Scene3D& scene,
                              detail::GraphResource prepass_depth_res,
                              detail::GraphResource prepass_normals_res,
                              detail::GraphResource screen_res, detail::GraphResource ssr_hist_res,
                              detail::GraphResource scene_world_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        const detail::SsrPlan plan =
            detail::ssr_plan(scene.ssr.settings, exec.scene_w, exec.scene_h);
        std::array<GraphResource, detail::kSsrTextures> made{};
        made.fill(kNoRes);
        for (std::uint32_t i = 0; i < detail::kSsrTextures; ++i) {
            const detail::PostSize sz = plan.sizes.at(i);
            if (sz.width != 0 && i != detail::kSsrFinal) {
                made.at(i) = exec.graph.transient("ssr " + std::to_string(i),
                                                  sw_color_shape(sw_ssr_format(i), sz));
            }
        }
        made.at(detail::kSsrFinal) = screen_res;
        const GraphResource hiz_mips = exec.graph.import("ssr hiz mips");
        const GraphResource color_mips = exec.graph.import("ssr color mips");
        std::array<bool, detail::kSsrTextures> written{};
        for (const detail::SsrStep& step : plan.steps) {
            if (step.pass == detail::SsrPass::CopyLevels) {
                const bool hiz = step.target == detail::kSsrHizMips;
                std::vector<GraphResource> reads;
                for (std::uint32_t l = 0; l < plan.levels; ++l) {
                    reads.push_back(made.at((hiz ? detail::kSsrHiz : detail::kSsrColor) + l));
                }
                exec.graph.add_pass({.name = hiz ? "ssr copy hiz levels" : "ssr copy color levels",
                                     .kind = GraphPassKind::Copy,
                                     .reads = std::move(reads),
                                     .writes = {hiz ? hiz_mips : color_mips}});
                continue;
            }
            std::vector<GraphResource> reads;
            for (const std::uint32_t idx : step.slots) {
                GraphResource r = kNoRes;
                if (idx == detail::kSsrDepthBuffer) {
                    r = prepass_depth_res;
                } else if (idx == detail::kSsrNormals) {
                    r = prepass_normals_res;
                } else if (idx == detail::kSsrLastFrame) {
                    r = ssr_hist_res;
                } else if (idx == detail::kSsrWorld) {
                    r = scene_world_res;
                } else if (idx < detail::kSsrTextures && written.at(idx)) {
                    r = made.at(idx);
                } else if (idx == detail::kSsrHizMips) {
                    r = hiz_mips;
                } else if (idx == detail::kSsrColorMips) {
                    r = color_mips;
                }
                if (r != kNoRes && std::ranges::find(reads, r) == reads.end()) {
                    reads.push_back(r);
                }
            }
            std::vector<GraphResource> writes{made.at(step.target)};
            written.at(step.target) = true;
            if (step.pass == detail::SsrPass::Trace) {
                writes.push_back(made.at(detail::kSsrMipLevel));
                written.at(detail::kSsrMipLevel) = true;
            }
            const bool is_final = step.target == detail::kSsrFinal;
            exec.graph.add_pass(
                {.name = "ssr " + std::string(detail::ssr_pass_name(step.pass)),
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = std::move(writes)},
                [&exec, &scene, is_final](const detail::GraphContext&) {
                    if (!is_final) {
                        return;
                    }
                    const detail::SsrImage ssr_normals{.width = exec.normals.width,
                                                       .height = exec.normals.height,
                                                       .channels = 4,
                                                       .values = exec.normals.values};
                    exec.reflections =
                        detail::run_ssr(scene.ssr, exec.ssr_seen, exec.ssr_staged.camera,
                                        exec.scene_w, exec.scene_h,
                                        {.depth = exec.prepass_depth,
                                         .normals = &ssr_normals,
                                         .last_frame = &exec.ssr_staged.image,
                                         .world = nullptr});
                    exec.maps.ssr = exec.reflections.values;
                    exec.maps.ao_width = exec.scene_w;
                });
        }
    }

    void add_hzb_retest_graph_pass(FrameExec& exec, const Scene3D& scene,
                                   detail::GraphResource depth_res, bool use_prepass_depth,
                                   bool cluster_pass2_ran, bool ordinary_pass2_ran) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        std::vector<GraphResource> reads{depth_res};
        std::vector<GraphResource> writes{exec.hzb_current_res};
        if (cluster_pass2_ran && exec.cluster_args_res != kNoRes) {
            reads.push_back(exec.cluster_args_res);
            writes.push_back(exec.cluster_args_res);
        }
        if (ordinary_pass2_ran && exec.mesh_draws_res != kNoRes) {
            reads.push_back(exec.mesh_draws_res);
            writes.push_back(exec.mesh_draws_res);
        }
        exec.graph.add_pass({.name = "hzb_retest",
                             .kind = GraphPassKind::Compute,
                             .reads = std::move(reads),
                             .writes = std::move(writes)},
                            [this, &exec, &scene, use_prepass_depth](const detail::GraphContext&) {
                                const std::span<const float> pass1_depth =
                                    use_prepass_depth
                                        ? std::span<const float>(exec.prepass_depth)
                                        : std::span<const float>(exec.active_depth_span());
                                exec.pass2_draws = run_hzb_pass2(exec, scene, pass1_depth);
                            });
    }

    void add_hzb_commit_graph_pass(FrameExec& exec, const Scene3D& scene,
                                   detail::GraphResource depth_res, bool use_prepass_depth) {
        exec.graph.add_pass({.name = "hzb_commit",
                             .kind = detail::GraphPassKind::Compute,
                             .reads = {depth_res},
                             .writes = {exec.hzb_current_res}},
                            [&exec, &scene, use_prepass_depth](const detail::GraphContext&) {
                                const std::span<const float> hzb_depth =
                                    use_prepass_depth
                                        ? std::span<const float>(exec.prepass_depth)
                                        : std::span<const float>(exec.active_depth_span());
                                update_hzb_history_staged(exec, scene, hzb_depth);
                            });
    }

    void add_color_graph_passes(FrameExec& exec, const Scene3D& scene,
                                detail::GraphResource scene_world_res,
                                detail::GraphResource depth_res,
                                detail::GraphResource prepass_normals_res,
                                detail::GraphResource prepass_depth_res,
                                detail::GraphResource screen_res,
                                detail::GraphResource hzb_hist_res, bool cluster_pass2_ran,
                                bool ordinary_pass2_ran, bool with_fx, bool is_ssr_prime) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        const bool fx_on = with_fx && exec.effects;
        const bool has_norm = exec.has_prepass && exec.has_meshes && exec.effect_normals;
        const bool uses_screen = exec.ssao || exec.ssr || exec.has_rays || exec.sdfgi;
        if (uses_screen) {
            exec.lighting = screen_res;
        }
        const bool forward_sky = (exec.forward || fx_on) && detail::sky_draws(scene);
        const bool update_hzb = !is_ssr_prime && !exec.has_prepass && exec.hzb_active;
        const bool need_hzb_split = update_hzb && hzb_hist_res != kNoRes;
        const bool any_pass2_ran = cluster_pass2_ran || ordinary_pass2_ran;
        const detail::PostSize render_size{.width = exec.scene_w, .height = exec.scene_h};
        const auto reset_world_and_depth = [this, &exec, is_ssr_prime]() {
            if (exec.forward || exec.capture) {
                if (exec.world.pixels.empty()) {
                    exec.world = cleared_world(exec.scene_w, exec.scene_h);
                }
                if (is_ssr_prime) {
                    exec.ssr_saved_sky = exec.world;
                    if (exec.lights != nullptr) {
                        exec.lights->ssao[3] = 0.0F;
                    }
                    exec.prime_depth.assign(exec.render_pixels, 0.0F);
                    exec.using_prime = true;
                } else {
                    if (exec.ssr && exec.lights != nullptr) {
                        exec.lights->ssao[3] = 1.0F;
                    }
                    exec.using_prime = false;
                }
            } else if (exec.compat_effects || exec.post) {
                if (exec.compat_world.pixels.empty()) {
                    exec.compat_world.width = exec.display_w;
                    exec.compat_world.height = exec.display_h;
                    exec.compat_world.pixels.resize(std::size_t{exec.display_w} * exec.display_h *
                                                    4);
                    clear_image(exec.compat_world, frame_.clear);
                }
            } else if (exec.frame_target != nullptr) {
                clear_image(*exec.frame_target, frame_.clear);
            }
        };
        const auto clear_world_and_depth = [this, &exec, is_ssr_prime]() {
            if (exec.forward || exec.capture) {
                exec.world = cleared_world(exec.scene_w, exec.scene_h);
                if (is_ssr_prime) {
                    exec.ssr_saved_sky = exec.world;
                    if (exec.lights != nullptr) {
                        exec.lights->ssao[3] = 0.0F;
                    }
                    exec.prime_depth.assign(exec.render_pixels, 0.0F);
                    exec.using_prime = true;
                } else {
                    if (exec.ssr && exec.lights != nullptr) {
                        exec.lights->ssao[3] = 1.0F;
                    }
                    exec.using_prime = false;
                    exec.depth.assign(exec.render_pixels, 0.0F);
                }
            } else if (exec.compat_effects || exec.post) {
                exec.compat_world.width = exec.display_w;
                exec.compat_world.height = exec.display_h;
                exec.compat_world.pixels.resize(std::size_t{exec.display_w} * exec.display_h * 4);
                clear_image(exec.compat_world, frame_.clear);
                exec.depth.assign(exec.render_pixels, 0.0F);
            } else if (exec.frame_target != nullptr) {
                clear_image(*exec.frame_target, frame_.clear);
                exec.depth.assign(exec.render_pixels, 0.0F);
            }
        };
        const auto color_reads = [&](bool load_world, bool load_depth) {
            auto reads = exec.mesh_reads(true);
            if (prepass_depth_res != kNoRes && !cluster_jobs_.empty()) {
                reads.push_back(prepass_depth_res);
            }
            if (load_world) {
                reads.push_back(scene_world_res);
            }
            if (load_depth) {
                reads.push_back(depth_res);
            }
            return reads;
        };
        const auto run_splats_into = [this, &exec, &scene](std::span<float> buffer) {
            if (!exec.has_splats) {
                return;
            }
            const WorldTarget target = exec.active_world_target();
            const std::vector<float> blend =
                detail::run_splats(scene.splats,
                                   {.width = target.width(),
                                    .height = target.height(),
                                    .view_projection = exec.camera.view_projection,
                                    .camera = detail::camera_place(scene.camera)},
                                   buffer, pool_);
            for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                const Float4 was = target.load(at);
                const float showing = blend[(at * 4) + 3];
                target.store(at, {blend[at * 4] + (was[0] * showing),
                                  blend[(at * 4) + 1] + (was[1] * showing),
                                  blend[(at * 4) + 2] + (was[2] * showing), was[3]});
            }
        };

        if (!exec.has_meshes) {
            exec.graph.add_pass({.name = is_ssr_prime ? "ssr_prime_clear" : "color_clear",
                                 .kind = GraphPassKind::Render,
                                 .reads = {},
                                 .writes = {scene_world_res, depth_res}},
                                [this, &exec, &scene, fx_on, forward_sky,
                                 reset_world_and_depth](const detail::GraphContext&) {
                                    reset_world_and_depth();
                                    exec.depth.assign(exec.render_pixels, 0.0F);
                                    if (exec.has_splats) {
                                        init_mesh_exec(exec, scene);
                                    }
                                    if (!forward_sky || !fx_on) {
                                        draw_sky(scene, exec.active_world_target(),
                                                 exec.sky_jitter);
                                    }
                                });
            if (fx_on) {
                add_effect_graph_passes(exec, scene, EffectCallback::PreOpaque, scene_world_res,
                                        depth_res, prepass_normals_res, has_norm, false);
                add_effect_graph_passes(exec, scene, EffectCallback::PostOpaque, scene_world_res,
                                        depth_res, prepass_normals_res, has_norm, false);
                if (forward_sky) {
                    exec.graph.add_pass({.name = "sky",
                                         .kind = GraphPassKind::Render,
                                         .reads = {scene_world_res, depth_res},
                                         .writes = {scene_world_res, depth_res}},
                                        [this, &exec, &scene](const detail::GraphContext&) {
                                            draw_sky(scene, exec.active_world_target(),
                                                     exec.sky_jitter);
                                        });
                }
                add_effect_graph_passes(exec, scene, EffectCallback::PostSky, scene_world_res,
                                        depth_res, prepass_normals_res, has_norm, false);
                add_effect_graph_passes(exec, scene, EffectCallback::PreTransparent,
                                        scene_world_res, depth_res, prepass_normals_res, has_norm,
                                        false);
                if (exec.has_splats) {
                    exec.graph.add_pass({.name = "splats",
                                         .kind = GraphPassKind::Render,
                                         .reads = {scene_world_res, depth_res},
                                         .writes = {scene_world_res, depth_res}},
                                        [&exec, run_splats_into](const detail::GraphContext&) {
                                            run_splats_into(exec.active_depth_span());
                                        });
                }
                add_effect_graph_passes(exec, scene, EffectCallback::PostTransparent,
                                        scene_world_res, depth_res, prepass_normals_res, has_norm,
                                        false);
            } else if (exec.has_splats) {
                exec.graph.add_pass({.name = "splats",
                                     .kind = GraphPassKind::Render,
                                     .reads = {scene_world_res, depth_res},
                                     .writes = {scene_world_res, depth_res}},
                                    [&exec, run_splats_into](const detail::GraphContext&) {
                                        run_splats_into(exec.active_depth_span());
                                    });
            }
            return;
        }

        if (!exec.subsurface && !fx_on && !exec.blending && !need_hzb_split && !exec.has_splats) {
            exec.graph.add_pass(
                {.name = is_ssr_prime ? "ssr_prime_color" : "color",
                 .kind = GraphPassKind::Render,
                 .reads = color_reads(false, false),
                 .writes = {scene_world_res, depth_res}},
                [this, &exec, &scene, reset_world_and_depth](const detail::GraphContext&) {
                    reset_world_and_depth();
                    if (!exec.deferred_sky) {
                        draw_sky(scene, exec.active_world_target(), exec.sky_jitter);
                    }
                    init_mesh_exec(exec, scene);
                    const std::span<float> buffer = exec.active_depth_span();
                    const auto shade_color = [this, &exec](const MeshShader& shader,
                                                           const MeshFragment& fragment,
                                                           std::size_t at) {
                        return shade_color_pixel(exec, shader, fragment, at);
                    };
                    if (exec.any_vis_jobs) {
                        run_color_opaque_vis(exec, scene, buffer, shade_color);
                        draw_background_sky_exec(exec, scene, buffer);
                        draw_some_exec(exec, scene, buffer, false, true, shade_color);
                    } else if (exec.deferred_sky && detail::sky_draws(scene)) {
                        draw_some_exec(exec, scene, buffer, true, false, shade_color);
                        draw_background_sky_exec(exec, scene, buffer);
                        draw_some_exec(exec, scene, buffer, false, true, shade_color);
                    } else {
                        draw_some_exec(exec, scene, buffer, true, true, shade_color);
                    }
                });
            return;
        }

        if (need_hzb_split && any_pass2_ran) {
            exec.graph.add_pass(
                {.name = "hzb_opaque",
                 .kind = GraphPassKind::Render,
                 .reads = color_reads(false, false),
                 .writes = {scene_world_res, depth_res}},
                [this, &exec, &scene, reset_world_and_depth](const detail::GraphContext&) {
                    reset_world_and_depth();
                    init_mesh_exec(exec, scene);
                    const std::span<float> buffer = exec.active_depth_span();
                    const auto shade_depth = [&exec](const MeshShader& shader,
                                                     const MeshFragment& fragment, std::size_t at) {
                        const WorldTarget target = exec.active_world_target();
                        const std::uint32_t target_w = target.width();
                        if (target_w == 0U ||
                            shader.material->transparency == Transparency::Alpha) {
                            return false;
                        }
                        return shade_mesh_pixel(shader, fragment,
                                                {static_cast<std::uint32_t>(at % target_w),
                                                 static_cast<std::uint32_t>(at / target_w)})
                            .has_value();
                    };
                    if (exec.any_pass2_pending || exec.any_vis_jobs) {
                        exec.color_ties.assign(exec.render_pixels, DepthTie{});
                    } else {
                        exec.color_ties.clear();
                    }
                    if (exec.any_vis_jobs) {
                        exec.vis_buffer.assign(exec.render_pixels, {0U, 0U});
                        draw_some_exec(exec, scene, buffer, true, false, shade_depth,
                                       exec.color_ties, true);
                        rasterize_vis_jobs(exec, scene, buffer, exec.color_ties);
                    } else {
                        draw_some_exec(exec, scene, buffer, true, false, shade_depth,
                                       exec.color_ties);
                    }
                });
            add_hzb_retest_graph_pass(exec, scene, depth_res, false, cluster_pass2_ran,
                                      ordinary_pass2_ran);
        }
        const bool pre_fx = fx_on && detail::has_effect_step(scene, EffectCallback::PreOpaque);
        if (pre_fx) {
            exec.graph.add_pass(
                {.name = "color_clear",
                 .kind = GraphPassKind::Render,
                 .reads = {},
                 .writes = {scene_world_res, depth_res}},
                [this, &exec, &scene, clear_world_and_depth](const detail::GraphContext&) {
                    clear_world_and_depth();
                    exec.color_ties.clear();
                    if (!exec.deferred_sky) {
                        draw_sky(scene, exec.active_world_target(), exec.sky_jitter);
                    }
                    init_mesh_exec(exec, scene);
                });
            add_effect_graph_passes(exec, scene, EffectCallback::PreOpaque, scene_world_res,
                                    depth_res, prepass_normals_res, has_norm, false);
        }
        exec.graph.add_pass(
            {.name = is_ssr_prime ? "ssr_prime_opaque" : "color_opaque",
             .kind = GraphPassKind::Render,
             .reads = color_reads(pre_fx, pre_fx),
             .writes = {scene_world_res, depth_res}},
            [this, &exec, &scene, pre_fx, need_hzb_split, any_pass2_ran, reset_world_and_depth,
             clear_world_and_depth](const detail::GraphContext&) {
                if (!pre_fx) {
                    if (need_hzb_split && any_pass2_ran) {
                        clear_world_and_depth();
                    } else {
                        reset_world_and_depth();
                    }
                    if (!exec.deferred_sky) {
                        draw_sky(scene, exec.active_world_target(), exec.sky_jitter);
                    }
                }
                init_mesh_exec(exec, scene);
                if (need_hzb_split && any_pass2_ran) {
                    merge_hzb_pass2_draws(exec, scene);
                }
                exec.color_ties.clear();
                const std::span<float> buffer = exec.active_depth_span();
                const auto shade_color = [this, &exec](const MeshShader& shader,
                                                       const MeshFragment& fragment,
                                                       std::size_t at) {
                    return shade_color_pixel(exec, shader, fragment, at);
                };
                if (exec.any_vis_jobs) {
                    run_color_opaque_vis(exec, scene, buffer, shade_color);
                } else {
                    draw_some_exec(exec, scene, buffer, true, false, shade_color);
                }
            });
        if (need_hzb_split) {
            add_hzb_commit_graph_pass(exec, scene, depth_res, false);
        }
        for (const PipelineStage stage : scene.pipeline_order.stages) {
            if (stage == PipelineStage::Subsurface && exec.subsurface) {
                const detail::GraphShape sss_shape =
                    sw_color_shape(SwFormat::Rgba16Float, render_size);
                const GraphResource light = exec.graph.transient("subsurface light", sss_shape);
                const GraphResource across = exec.graph.transient("subsurface across", sss_shape);
                auto mesh_inputs = exec.mesh_reads(true);
                mesh_inputs.push_back(depth_res);
                exec.graph.add_pass(
                    {.name = "subsurface light",
                     .kind = GraphPassKind::Render,
                     .reads = std::move(mesh_inputs),
                     .writes = {light}},
                    [this, &exec, &scene](const detail::GraphContext&) {
                        const std::span<float> buffer = exec.active_depth_span();
                        const WorldTarget target = exec.active_world_target();
                        exec.sss_light.assign(exec.render_pixels * 4, 0.0F);
                        exec.sss_scattered = false;
                        for (const std::size_t index : exec.order) {
                            const detail::MeshDraw& draw = mesh_draws_[index];
                            if (draw.shadows == ShadowCasting::ShadowsOnly ||
                                (draw.layers & scene.camera_layer_mask) == 0 ||
                                !detail::draws_subsurface(draw.material)) {
                                continue;
                            }
                            if (const auto vit = exec.vis_mesh_to_job.find(draw.mesh);
                                vit != exec.vis_mesh_to_job.end()) {
                                const PreparedVisJob* pv = find_prepared_vis_job(
                                    exec, cluster_jobs_[vit->second].vis_job_id);
                                if (pv == nullptr) {
                                    continue;
                                }
                                exec.sss_scattered = true;
                                const std::uint32_t w = target.width();
                                if (w == 0U) {
                                    continue;
                                }
                                for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                                    if (exec.vis_buffer[at][0] != pv->job_id) {
                                        continue;
                                    }
                                    detail::MeshPixel pixel;
                                    if (!decode_vis_pixel(exec, *pv, exec.vis_buffer[at][1],
                                                          static_cast<std::uint32_t>(at % w),
                                                          static_cast<std::uint32_t>(at / w),
                                                          pixel)) {
                                        continue;
                                    }
                                    Float4 diffuse{};
                                    const auto color =
                                        detail::shade_mesh(pv->shader.surface, *pv->shader.scene,
                                                           *pv->shader.maps, pixel, &diffuse);
                                    if (color) {
                                        for (std::size_t c = 0; c < 4; ++c) {
                                            exec.sss_light[(at * 4) + c] =
                                                detail::round_half(diffuse.at(c));
                                        }
                                    }
                                }
                                continue;
                            }
                            exec.sss_scattered = true;
                            draw_mesh(
                                draw, exec.camera, *exec.lights, exec.maps, buffer, target,
                                [&](const MeshShader& shader, const MeshFragment& fragment,
                                    std::size_t at) {
                                    Float4 diffuse{};
                                    const std::uint32_t target_w = target.width();
                                    if (target_w == 0U) {
                                        return false;
                                    }
                                    const auto color = shade_mesh_pixel(
                                        shader, fragment,
                                        {static_cast<std::uint32_t>(at % target_w),
                                         static_cast<std::uint32_t>(at / target_w)},
                                        &diffuse);
                                    if (color) {
                                        for (std::size_t c = 0; c < 4; ++c) {
                                            exec.sss_light[(at * 4) + c] =
                                                detail::round_half(diffuse.at(c));
                                        }
                                    }
                                    return false;
                                },
                                exec.corners, true);
                        }
                    });
                exec.graph.add_pass({.name = "subsurface across",
                                     .kind = GraphPassKind::Render,
                                     .reads = {light, depth_res},
                                     .writes = {across}});
                exec.graph.add_pass(
                    {.name = "subsurface down",
                     .kind = GraphPassKind::Render,
                     .reads = {across, light, depth_res, scene_world_res},
                     .writes = {scene_world_res}},
                    [&exec, &scene](const detail::GraphContext&) {
                        if (!exec.sss_scattered) {
                            return;
                        }
                        const std::span<float> buffer = exec.active_depth_span();
                        const WorldTarget target = exec.active_world_target();
                        if (target.bytes == nullptr && target.hdr == nullptr) {
                            return;
                        }
                        const std::vector<float> change = detail::run_subsurface(
                            scene, target.width(), target.height(), exec.sss_light, buffer);
                        for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                            const Float4 was = target.load(at);
                            target.store(at,
                                         {was[0] + change[at * 4], was[1] + change[(at * 4) + 1],
                                          was[2] + change[(at * 4) + 2], was[3]});
                        }
                    });
            }
            if (stage == PipelineStage::MeshBlend && exec.blending) {
                const GraphResource slots = exec.graph.transient(
                    "mesh blend slots", sw_color_shape(SwFormat::Rgba8Unorm, render_size));
                const GraphResource scr = exec.graph.transient(
                    "mesh blend world", sw_color_shape(SwFormat::Rgba16Float, render_size));
                auto mesh_inputs = exec.mesh_reads(false);
                mesh_inputs.push_back(depth_res);
                exec.graph.add_pass(
                    {.name = "mesh blend slots",
                     .kind = GraphPassKind::Render,
                     .reads = std::move(mesh_inputs),
                     .writes = {slots}},
                    [this, &exec, &scene](const detail::GraphContext&) {
                        std::vector<detail::MeshBlendDraw> blend_draws;
                        exec.blend_at.clear();
                        for (const std::size_t index : exec.order) {
                            const detail::MeshDraw& draw = mesh_draws_[index];
                            if (draw.shadows == ShadowCasting::ShadowsOnly ||
                                (draw.layers & scene.camera_layer_mask) == 0 ||
                                !detail::draws_mesh_blend(draw.material)) {
                                continue;
                            }
                            if (const SoftwareShader* game = find_shader(draw.material.shader);
                                game != nullptr && game->vertex.has_value()) {
                                continue;
                            }
                            const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
                            blend_draws.push_back(detail::mesh_blend_draw(
                                draw.material, bounds.low, bounds.high, draw.transform));
                            exec.blend_at.push_back(index);
                        }
                        exec.blend_table = detail::mesh_blend_table(blend_draws);
                        if (std::ranges::none_of(exec.blend_table.slots,
                                                 [](std::uint32_t slot) { return slot != 0; })) {
                            exec.blend_slots.clear();
                            return;
                        }
                        const std::span<float> buffer = exec.active_depth_span();
                        const WorldTarget target = exec.active_world_target();
                        exec.blend_slots.assign(exec.render_pixels * 4, 0.0F);
                        for (std::size_t d = 0; d < exec.blend_at.size(); ++d) {
                            const std::uint32_t slot = exec.blend_table.slots[d];
                            if (slot == 0) {
                                continue;
                            }
                            const detail::MeshDraw& draw = mesh_draws_[exec.blend_at[d]];
                            const detail::Float4 color = detail::mesh_blend_slot_color(slot);
                            if (const auto vit = exec.vis_mesh_to_job.find(draw.mesh);
                                vit != exec.vis_mesh_to_job.end()) {
                                const PreparedVisJob* pv = find_prepared_vis_job(
                                    exec, cluster_jobs_[vit->second].vis_job_id);
                                if (pv == nullptr) {
                                    continue;
                                }
                                for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                                    if (exec.vis_buffer[at][0] != pv->job_id) {
                                        continue;
                                    }
                                    std::copy(color.begin(), color.end(),
                                              exec.blend_slots.begin() +
                                                  static_cast<std::ptrdiff_t>(at * 4));
                                }
                                continue;
                            }
                            draw_mesh(
                                draw, exec.camera, *exec.lights, exec.maps, buffer, target,
                                [&](const MeshShader& shader, const MeshFragment& fragment,
                                    std::size_t at) {
                                    const std::uint32_t target_w = target.width();
                                    if (shader.material->shader == ShaderId::None &&
                                        (target_w == 0U ||
                                         !shade_mesh_pixel(
                                             shader, fragment,
                                             {static_cast<std::uint32_t>(at % target_w),
                                              static_cast<std::uint32_t>(at / target_w)}))) {
                                        return false;
                                    }
                                    std::copy(color.begin(), color.end(),
                                              exec.blend_slots.begin() +
                                                  static_cast<std::ptrdiff_t>(at * 4));
                                    return false;
                                },
                                exec.corners, true);
                        }
                    });
                exec.graph.add_pass({.name = "mesh blend copy",
                                     .kind = GraphPassKind::Copy,
                                     .reads = {scene_world_res},
                                     .writes = {scr}},
                                    [&exec](const detail::GraphContext&) {
                                        if (exec.blend_slots.empty()) {
                                            return;
                                        }
                                        const WorldTarget target = exec.active_world_target();
                                        exec.blend_world.resize(exec.render_pixels * 4);
                                        for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                                            const Float4 was = target.load(at);
                                            std::copy(was.begin(), was.end(),
                                                      exec.blend_world.begin() +
                                                          static_cast<std::ptrdiff_t>(at * 4));
                                        }
                                    });
                exec.graph.add_pass(
                    {.name = "mesh blend",
                     .kind = GraphPassKind::Render,
                     .reads = {scr, slots, depth_res, scene_world_res},
                     .writes = {scene_world_res}},
                    [&exec, &scene](const detail::GraphContext&) {
                        if (exec.blend_slots.empty()) {
                            return;
                        }
                        const std::span<float> buffer = exec.active_depth_span();
                        const WorldTarget target = exec.active_world_target();
                        if (target.bytes == nullptr && target.hdr == nullptr) {
                            return;
                        }
                        const std::vector<float> blended = detail::run_mesh_blend(
                            detail::mesh_blend_uniforms(scene, target.width(), target.height(),
                                                        exec.blend_table.largest),
                            exec.blend_table.records, exec.blend_world, buffer, exec.blend_slots);
                        for (std::size_t at = 0; at < exec.render_pixels; ++at) {
                            target.store(at, {blended[at * 4], blended[(at * 4) + 1],
                                              blended[(at * 4) + 2], blended[(at * 4) + 3]});
                        }
                    });
            }
        }
        if (fx_on) {
            add_effect_graph_passes(exec, scene, EffectCallback::PostOpaque, scene_world_res,
                                    depth_res, prepass_normals_res, has_norm, false);
        }
        const bool post_sky_fx =
            fx_on && (detail::has_effect_step(scene, EffectCallback::PostSky) ||
                      detail::has_effect_step(scene, EffectCallback::PreTransparent));
        if (forward_sky && post_sky_fx) {
            exec.graph.add_pass({.name = "sky",
                                 .kind = GraphPassKind::Render,
                                 .reads = {scene_world_res, depth_res},
                                 .writes = {scene_world_res, depth_res}},
                                [this, &exec, &scene](const detail::GraphContext&) {
                                    draw_background_sky_exec(exec, scene, exec.active_depth_span());
                                });
        }
        if (fx_on) {
            add_effect_graph_passes(exec, scene, EffectCallback::PostSky, scene_world_res,
                                    depth_res, prepass_normals_res, has_norm, false);
            add_effect_graph_passes(exec, scene, EffectCallback::PreTransparent, scene_world_res,
                                    depth_res, prepass_normals_res, has_norm, false);
        }
        std::vector<GraphResource> bl_reads{scene_world_res, depth_res};
        if (uses_screen) {
            bl_reads.push_back(screen_res);
        }
        exec.graph.add_pass({.name = "color_blended",
                             .kind = GraphPassKind::Render,
                             .reads = std::move(bl_reads),
                             .writes = {scene_world_res, depth_res}},
                            [this, &exec, &scene, forward_sky, post_sky_fx,
                             run_splats_into](const detail::GraphContext&) {
                                const std::span<float> buffer = exec.active_depth_span();
                                if (!(forward_sky && post_sky_fx)) {
                                    draw_background_sky_exec(exec, scene, buffer);
                                }
                                run_splats_into(buffer);
                                const auto shade_color = [this, &exec](const MeshShader& shader,
                                                                       const MeshFragment& fragment,
                                                                       std::size_t at) {
                                    return shade_color_pixel(exec, shader, fragment, at);
                                };
                                draw_some_exec(exec, scene, buffer, false, true, shade_color);
                            });
        if (fx_on) {
            add_effect_graph_passes(exec, scene, EffectCallback::PostTransparent, scene_world_res,
                                    depth_res, prepass_normals_res, has_norm, false);
        }
    }

    void add_fsr_graph_passes(FrameExec& exec, const Scene3D& scene,
                              detail::GraphResource color_res, detail::GraphResource depth_res,
                              detail::GraphResource vel_res, detail::GraphResource out_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        const detail::PostSize render_size{.width = exec.scene_w, .height = exec.scene_h};
        const detail::PostSize display_size{.width = exec.display_w, .height = exec.display_h};
        const auto build_frame = [&]() {
            return detail::Fsr2Frame{.render_width = exec.scene_w,
                                     .render_height = exec.scene_h,
                                     .display_width = exec.display_w,
                                     .display_height = exec.display_h,
                                     .jitter = exec.fsr2_camera.jitter,
                                     .projection = scene.projection,
                                     .view_projection = exec.view_projection,
                                     .previous = exec.fsr2_first_frame ? exec.view_projection
                                                                       : exec.fsr2_prev_vp,
                                     .sharpness = scene.fsr2.value_or(Fsr2Scaling{}).sharpness,
                                     .frame_index = exec.fsr2_next_clock.frames,
                                     .phases = exec.fsr2_next_clock.phases};
        };
        if (exec.fsr2_active->temporal != nullptr) {
            const GraphResource d_depth = exec.graph.transient(
                "fsr_ext_dilated_depth", sw_color_shape(SwFormat::R32Float, render_size));
            const GraphResource lock_luma = exec.graph.transient(
                "fsr_ext_lock_luma", sw_color_shape(SwFormat::R16Float, render_size));
            const GraphResource scaled = exec.graph.transient(
                "fsr_ext_scaled", sw_color_shape(SwFormat::Rgba16Float, display_size, true));
            const GraphResource hm_next = exec.graph.import("fsr_ext_hist_motion_next");
            exec.graph.add_pass(
                {.name = "fsr_ext_dilate",
                 .kind = GraphPassKind::Render,
                 .reads = {depth_res, vel_res, color_res},
                 .writes = {d_depth, hm_next, lock_luma}},
                [&exec, build_frame](const detail::GraphContext&) {
                    exec.depth.resize(exec.render_pixels, 0.0F);
                    exec.velocity.resize(exec.render_pixels * 2, detail::kInvalidMotion);
                    const detail::Fsr2Uniforms uniforms = detail::fsr2_uniforms(build_frame());
                    const detail::Fsr2Inputs inputs{
                        .color = exec.world.pixels, .depth = exec.depth, .motion = exec.velocity};
                    exec.ext_motion = detail::run_fsr2_dilate(uniforms, inputs);
                });
            exec.graph.add_pass(
                {.name = "fsr_ext_upscale",
                 .kind = GraphPassKind::Compute,
                 .reads = {color_res, depth_res, hm_next},
                 .writes = {scaled}},
                [&exec, &scene, build_frame](const detail::GraphContext&) {
                    const detail::Fsr2Frame frame = build_frame();
                    const detail::Fsr2Uniforms uniforms = detail::fsr2_uniforms(frame);
                    Fsr2State& state = *exec.fsr2_active;
                    const std::size_t out_size = std::size_t{exec.display_w} * exec.display_h * 4;
                    state.output.assign(out_size, 0.0F);
                    std::vector<float> color(exec.world.pixels.begin(), exec.world.pixels.end());
                    std::vector<float> depth(exec.depth.begin(), exec.depth.end());
                    const auto tex = [](std::uint32_t w, std::uint32_t h, std::span<float> pixels) {
                        return NativeTexture{.width = w, .height = h, .pixels = pixels};
                    };
                    const TemporalFrame temporal{
                        .device = {.backend = Backend::Software},
                        .commands = nullptr,
                        .size = {.render_width = frame.render_width,
                                 .render_height = frame.render_height,
                                 .output_width = frame.display_width,
                                 .output_height = frame.display_height},
                        .color = tex(frame.render_width, frame.render_height, color),
                        .depth = tex(frame.render_width, frame.render_height, depth),
                        .motion = tex(frame.render_width, frame.render_height, exec.ext_motion),
                        .output = tex(frame.display_width, frame.display_height, state.output),
                        .jitter = {uniforms.jitter_scale[0], uniforms.jitter_scale[1]},
                        .reset = frame.frame_index == 0,
                        .sharpness = frame.sharpness,
                        .projection = scene.projection,
                        .camera = scene.camera};
                    if (auto done = state.temporal->upscale(temporal); !done) {
                        log::error("the temporal upscaler failed",
                                   {{"upscaler", state.added}, {"error", done.error().message}});
                        state.clock = {};
                        state.view_projection = {};
                        state.jitter = {};
                        state.output.clear();
                        exec.fsr2_reset_existing = true;
                        exec.error = done.error();
                    }
                });
            exec.graph.add_pass({.name = "fsr_ext_copy",
                                 .kind = GraphPassKind::Copy,
                                 .reads = {scaled},
                                 .writes = {out_res}},
                                [&exec](const detail::GraphContext&) {
                                    Fsr2State& state = *exec.fsr2_active;
                                    for (float& value : state.output) {
                                        value = detail::round_half(value);
                                    }
                                    exec.upscaled.width = exec.display_w;
                                    exec.upscaled.height = exec.display_h;
                                    exec.upscaled.pixels = state.output;
                                    exec.fsr2_next_vp = exec.view_projection;
                                    exec.fsr2_next_jitter = exec.fsr2_camera.jitter;
                                    exec.fsr2_updated = true;
                                });
            return;
        }
        const GraphResource reconstructed = exec.graph.import("fsr_reconstructed");
        if (exec.fsr3) {
            const auto [hw, hh] = detail::fsr3_half_size(exec.scene_w, exec.scene_h);
            const detail::PostSize half_size{.width = hw, .height = hh};
            const GraphResource d_depth = exec.graph.transient(
                "fsr3_dilated_depth", sw_color_shape(SwFormat::R32Float, render_size));
            const GraphResource d_motion = exec.graph.transient(
                "fsr3_dilated_motion", sw_color_shape(SwFormat::Rg16Float, render_size));
            const GraphResource f_depth = exec.graph.transient(
                "fsr3_farthest_depth", sw_color_shape(SwFormat::R16Float, render_size));
            const GraphResource f_half = exec.graph.transient(
                "fsr3_farthest_half", sw_color_shape(SwFormat::R16Float, half_size));
            const GraphResource sc = exec.graph.transient(
                "fsr3_shading_change", sw_color_shape(SwFormat::R8Unorm, half_size));
            const GraphResource masks = exec.graph.transient(
                "fsr3_masks", sw_color_shape(SwFormat::Rgba8Unorm, render_size));
            const GraphResource inst = exec.graph.transient(
                "fsr3_instability", sw_color_shape(SwFormat::R16Float, render_size));
            const GraphResource locks = exec.graph.transient(
                "fsr3_new_locks", sw_color_shape(SwFormat::R8Unorm, display_size));
            std::array<GraphResource, detail::kFsr3ShadingLevels> lvls{};
            for (std::uint32_t l = 0; l < detail::kFsr3ShadingLevels; ++l) {
                const auto [lw, lh] = detail::fsr3_level_size(exec.scene_w, exec.scene_h, l);
                lvls.at(l) = exec.graph.transient("fsr3_level_" + std::to_string(l),
                                                  sw_color_shape(SwFormat::Rg16Float, {lw, lh}));
            }
            const GraphResource hc_last = exec.graph.import("fsr3_hist_color_last");
            const GraphResource hc_next = exec.graph.import("fsr3_hist_color_next");
            const GraphResource hl_last = exec.graph.import("fsr3_hist_luma_last");
            const GraphResource hl_next = exec.graph.import("fsr3_hist_luma_next");
            const GraphResource ha_last = exec.graph.import("fsr3_hist_accum_last");
            const GraphResource ha_next = exec.graph.import("fsr3_hist_accum_next");
            const GraphResource hls_last = exec.graph.import("fsr3_hist_lumas_last");
            const GraphResource hls_next = exec.graph.import("fsr3_hist_lumas_next");
            if (exec.fsr2_first_frame) {
                exec.graph.add_pass({.name = "fsr3_clear_history",
                                     .kind = GraphPassKind::Render,
                                     .reads = {},
                                     .writes = {hc_last, hl_last, ha_last, hls_last}});
            }
            exec.graph.add_pass({.name = "fsr3_prepare",
                                 .kind = GraphPassKind::Render,
                                 .reads = {depth_res, vel_res, color_res},
                                 .writes = {d_depth, d_motion, f_depth, hl_next}});
            exec.graph.add_pass({.name = "fsr3_reconstruct_clear",
                                 .kind = GraphPassKind::Compute,
                                 .reads = {d_depth, d_motion},
                                 .writes = {reconstructed}});
            exec.graph.add_pass({.name = "fsr3_reconstruct_scatter",
                                 .kind = GraphPassKind::Compute,
                                 .reads = {d_depth, d_motion},
                                 .writes = {reconstructed}});
            exec.graph.add_pass({.name = "fsr3_pyramid",
                                 .kind = GraphPassKind::Render,
                                 .reads = {f_depth, d_motion, hl_next, hl_last},
                                 .writes = {f_half, lvls[0]}});
            for (std::uint32_t l = 1; l < detail::kFsr3ShadingLevels; ++l) {
                exec.graph.add_pass({.name = "fsr3_reduce_" + std::to_string(l),
                                     .kind = GraphPassKind::Render,
                                     .reads = {lvls.at(l - 1)},
                                     .writes = {lvls.at(l)}});
            }
            exec.graph.add_pass({.name = "fsr3_shading_change",
                                 .kind = GraphPassKind::Render,
                                 .reads = {lvls[0], lvls[1], lvls[2]},
                                 .writes = {sc}});
            exec.graph.add_pass({.name = "fsr3_reactivity",
                                 .kind = GraphPassKind::Render,
                                 .reads = {d_motion, d_depth, sc, ha_last, reconstructed},
                                 .writes = {masks, ha_next}});
            exec.graph.add_pass({.name = "fsr3_lock",
                                 .kind = GraphPassKind::Render,
                                 .reads = {hl_next},
                                 .writes = {locks}});
            exec.graph.add_pass({.name = "fsr3_instability",
                                 .kind = GraphPassKind::Render,
                                 .reads = {d_motion, masks, hl_next, hls_last},
                                 .writes = {hls_next, inst}});
            exec.graph.add_pass(
                {.name = "fsr3_accumulate",
                 .kind = GraphPassKind::Render,
                 .reads = {color_res, d_motion, inst, f_half, masks, hc_last, locks},
                 .writes = {hc_next}});
            exec.graph.add_pass(
                {.name = "fsr3_rcas",
                 .kind = GraphPassKind::Render,
                 .reads = {hc_next},
                 .writes = {out_res}},
                [&exec, build_frame](const detail::GraphContext&) {
                    exec.depth.resize(exec.render_pixels, 0.0F);
                    exec.velocity.resize(exec.render_pixels * 2, detail::kInvalidMotion);
                    exec.upscaled.width = exec.display_w;
                    exec.upscaled.height = exec.display_h;
                    exec.upscaled.pixels.resize(std::size_t{exec.display_w} * exec.display_h * 4);
                    const detail::Fsr2Inputs inputs{
                        .color = exec.world.pixels, .depth = exec.depth, .motion = exec.velocity};
                    detail::run_fsr3(detail::fsr3_uniforms(build_frame(), exec.fsr2_prev_jitter),
                                     inputs, exec.fsr2_active->history3, exec.upscaled.pixels);
                    exec.fsr2_next_vp = exec.view_projection;
                    exec.fsr2_next_jitter = exec.fsr2_camera.jitter;
                    exec.fsr2_updated = true;
                });
            return;
        }
        const auto [mw, mh] = detail::fsr2_luma_mip_size(exec.scene_w, exec.scene_h);
        const GraphResource luma_mip = exec.graph.transient(
            "fsr2_luma_mip", sw_color_shape(SwFormat::R16Float, {.width = mw, .height = mh}));
        const GraphResource d_depth = exec.graph.transient(
            "fsr2_dilated_depth", sw_color_shape(SwFormat::R32Float, render_size));
        const GraphResource lock_luma =
            exec.graph.transient("fsr2_lock_luma", sw_color_shape(SwFormat::R16Float, render_size));
        const GraphResource prepared = exec.graph.transient(
            "fsr2_prepared", sw_color_shape(SwFormat::Rgba16Float, render_size));
        const GraphResource reactive =
            exec.graph.transient("fsr2_reactive", sw_color_shape(SwFormat::Rg8Unorm, render_size));
        const GraphResource locks = exec.graph.transient(
            "fsr2_new_locks", sw_color_shape(SwFormat::R16Float, display_size));
        const GraphResource hc_last = exec.graph.import("fsr2_hist_color_last");
        const GraphResource hc_next = exec.graph.import("fsr2_hist_color_next");
        const GraphResource hlk_last = exec.graph.import("fsr2_hist_lock_last");
        const GraphResource hlk_next = exec.graph.import("fsr2_hist_lock_next");
        const GraphResource hlu_last = exec.graph.import("fsr2_hist_luma_last");
        const GraphResource hlu_next = exec.graph.import("fsr2_hist_luma_next");
        const GraphResource hm_last = exec.graph.import("fsr2_hist_motion_last");
        const GraphResource hm_next = exec.graph.import("fsr2_hist_motion_next");
        if (exec.fsr2_first_frame) {
            exec.graph.add_pass({.name = "fsr2_clear_history",
                                 .kind = GraphPassKind::Render,
                                 .reads = {},
                                 .writes = {hc_last, hlk_last, hlu_last, hm_last}});
        }
        exec.graph.add_pass({.name = "fsr2_luma",
                             .kind = GraphPassKind::Render,
                             .reads = {color_res},
                             .writes = {luma_mip}});
        exec.graph.add_pass({.name = "fsr2_dilate",
                             .kind = GraphPassKind::Render,
                             .reads = {depth_res, vel_res, color_res},
                             .writes = {d_depth, hm_next, lock_luma}});
        exec.graph.add_pass({.name = "fsr2_reconstruct_clear",
                             .kind = GraphPassKind::Compute,
                             .reads = {d_depth, hm_next},
                             .writes = {reconstructed}});
        exec.graph.add_pass({.name = "fsr2_reconstruct_scatter",
                             .kind = GraphPassKind::Compute,
                             .reads = {d_depth, hm_next},
                             .writes = {reconstructed}});
        exec.graph.add_pass(
            {.name = "fsr2_depth_clip",
             .kind = GraphPassKind::Render,
             .reads = {hm_next, d_depth, color_res, hm_last, vel_res, depth_res, reconstructed},
             .writes = {prepared, reactive}});
        exec.graph.add_pass({.name = "fsr2_lock",
                             .kind = GraphPassKind::Render,
                             .reads = {lock_luma},
                             .writes = {locks}});
        exec.graph.add_pass(
            {.name = "fsr2_accumulate",
             .kind = GraphPassKind::Render,
             .reads = {hm_next, prepared, reactive, hc_last, hlk_last, locks, luma_mip, hlu_last},
             .writes = {hc_next, hlk_next, hlu_next}});
        exec.graph.add_pass(
            {.name = "fsr2_rcas",
             .kind = GraphPassKind::Render,
             .reads = {hc_next},
             .writes = {out_res}},
            [&exec, build_frame](const detail::GraphContext&) {
                exec.depth.resize(exec.render_pixels, 0.0F);
                exec.velocity.resize(exec.render_pixels * 2, detail::kInvalidMotion);
                exec.upscaled.width = exec.display_w;
                exec.upscaled.height = exec.display_h;
                exec.upscaled.pixels.resize(std::size_t{exec.display_w} * exec.display_h * 4);
                const detail::Fsr2Inputs inputs{
                    .color = exec.world.pixels, .depth = exec.depth, .motion = exec.velocity};
                detail::run_fsr2(detail::fsr2_uniforms(build_frame()), inputs,
                                 exec.fsr2_active->history, exec.upscaled.pixels);
                exec.fsr2_next_vp = exec.view_projection;
                exec.fsr2_next_jitter = exec.fsr2_camera.jitter;
                exec.fsr2_updated = true;
            });
    }

    static Brightness measure_brightness_staged(const PostProcess& post,
                                                const detail::HdrImage& world,
                                                const std::optional<Brightness>& prev) {
        const bool set = !prev || prev->width != world.width || prev->height != world.height ||
                         prev->version != post.auto_exposure_version;
        const float previous = prev ? prev->value : 0.0F;
        const std::vector<detail::PostSize> plan =
            detail::luminance_plan(world.width, world.height);
        detail::LuminanceImage level;
        detail::run_luminance_pass(
            detail::luminance_uniforms(post, detail::ForwardPass::LuminanceFirst,
                                       {.width = world.width, .height = world.height}, plan[0],
                                       plan.size() == 1),
            world, level);
        for (std::size_t i = 1; i < plan.size(); ++i) {
            const bool last = i + 1 == plan.size() && !set;
            detail::LuminanceImage next;
            detail::run_luminance_pass(
                detail::luminance_uniforms(post,
                                           last ? detail::ForwardPass::LuminanceFinal
                                                : detail::ForwardPass::Luminance,
                                           plan.at(i - 1), plan.at(i), i + 1 == plan.size()),
                level, previous, next);
            level = std::move(next);
        }
        return Brightness{.width = world.width,
                          .height = world.height,
                          .version = post.auto_exposure_version,
                          .value = level.values.at(0)};
    }

    void
    add_forward_post_graph_passes(FrameExec& exec, const Scene3D& scene, bool clear_world,
                                  bool allow_dof_and_blur, detail::GraphResource forward_world_res,
                                  detail::GraphResource depth_res, detail::GraphResource motion_res,
                                  detail::GraphResource frame_res, detail::GraphResource ldr_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        const detail::PostSize display_size{.width = exec.display_w, .height = exec.display_h};
        if (clear_world) {
            exec.graph.add_pass({.name = "forward_clear",
                                 .kind = GraphPassKind::Render,
                                 .reads = {},
                                 .writes = {forward_world_res}},
                                [this, &exec](const detail::GraphContext&) {
                                    exec.world = cleared_world(exec.display_w, exec.display_h);
                                });
        }
        add_effect_graph_passes(exec, scene, EffectCallback::PostUpscale, forward_world_res, kNoRes,
                                kNoRes, false, true);
        GraphResource post_src = forward_world_res;
        GraphResource brightness = kNoRes;
        std::vector<GraphResource> glow_lvls;
        const GraphResource tonemap_dst = exec.post_tonemap ? ldr_res : frame_res;
        const detail::PostSize depth_size =
            exec.fsr2 ? detail::PostSize{.width = exec.scene_w, .height = exec.scene_h}
                      : detail::PostSize{};
        for (const PipelineStage stage : scene.pipeline_order.stages) {
            switch (stage) {
            case PipelineStage::Dof: {
                if (!allow_dof_and_blur || !detail::uses_dof(scene.post)) {
                    break;
                }
                const std::vector<detail::DofStep> steps =
                    detail::dof_plan(scene.post, exec.display_w, exec.display_h);
                if (steps.empty()) {
                    break;
                }
                const GraphResource dof_input = post_src;
                const detail::PostSize half{.width = std::max(exec.display_w >> 1U, 1U),
                                            .height = std::max(exec.display_h >> 1U, 1U)};
                std::array<GraphResource, 5> dof{};
                for (std::size_t i = 0; i < dof.size(); ++i) {
                    const detail::PostSize sz = i == 2 || i == 3 ? half : display_size;
                    dof.at(i) = exec.graph.transient("dof_" + std::to_string(i),
                                                     sw_color_shape(SwFormat::Rgba16Float, sz));
                }
                const auto res_of = [&](detail::DofTexture which) {
                    return which == detail::DofTexture::World
                               ? dof_input
                               : dof.at(static_cast<std::size_t>(which) - 1);
                };
                for (std::size_t s = 0; s < steps.size(); ++s) {
                    const detail::DofStep& step = steps[s];
                    const bool is_last = s + 1 == steps.size();
                    const GraphResource step_src = res_of(step.source);
                    std::vector<GraphResource> reads{step_src, depth_res};
                    if (dof_input != step_src) {
                        reads.push_back(dof_input);
                    }
                    exec.graph.add_pass(
                        {.name = "dof",
                         .kind = GraphPassKind::Render,
                         .reads = std::move(reads),
                         .writes = {res_of(step.target)}},
                        [&exec, &scene, depth_size, is_last](const detail::GraphContext&) {
                            if (!is_last) {
                                return;
                            }
                            exec.depth.resize(exec.render_pixels, 0.0F);
                            exec.dof_out = depth_of_field(scene, exec.current_post_hdr(),
                                                          exec.depth, depth_size);
                            exec.post_src_hdr = &exec.dof_out;
                        });
                }
                post_src = res_of(detail::DofTexture::Out);
                break;
            }
            case PipelineStage::MotionBlur: {
                if (!allow_dof_and_blur || !detail::uses_motion_blur(scene)) {
                    break;
                }
                const GraphResource blur_dst = exec.graph.transient(
                    "motion_blur", sw_color_shape(SwFormat::Rgba16Float, display_size));
                std::vector<GraphResource> reads{post_src, depth_res};
                if (motion_res != kNoRes) {
                    reads.push_back(motion_res);
                }
                exec.graph.add_pass(
                    {.name = "motion_blur",
                     .kind = GraphPassKind::Render,
                     .reads = std::move(reads),
                     .writes = {blur_dst}},
                    [&exec, &scene, depth_size](const detail::GraphContext&) {
                        exec.depth.resize(exec.render_pixels, 0.0F);
                        const detail::HdrImage& src = exec.current_post_hdr();
                        const Mat4 previous =
                            exec.blur_was_primed ? exec.blur_prev_vp : exec.view_projection;
                        exec.blur_staged = {.view_projection = exec.view_projection,
                                            .primed = true};
                        exec.blur_updated = true;
                        detail::run_motion_blur_pass(
                            detail::motion_blur_uniforms(
                                scene.post, src.width, src.height,
                                detail::reprojection(exec.view_projection, previous), depth_size,
                                exec.blur_motion_staged.empty()),
                            src, exec.depth, exec.blur_motion_staged, exec.blur_out);
                        exec.post_src_hdr = &exec.blur_out;
                    });
                post_src = blur_dst;
                break;
            }
            case PipelineStage::AutoExposure: {
                if (!scene.post.auto_exposure) {
                    break;
                }
                const std::vector<detail::PostSize> plan =
                    detail::luminance_plan(exec.display_w, exec.display_h);
                const GraphResource prev_b = exec.graph.import("brightness_prev");
                const GraphResource next_b = exec.graph.import("brightness_next");
                GraphResource src = post_src;
                for (std::size_t i = 0; i < plan.size(); ++i) {
                    const bool is_last = i + 1 == plan.size();
                    const GraphResource lvl =
                        is_last
                            ? next_b
                            : exec.graph.transient("luminance_" + std::to_string(i),
                                                   sw_color_shape(SwFormat::R32Float, plan.at(i)));
                    std::vector<GraphResource> reads{src, prev_b};
                    if (i > 0) {
                        reads.push_back(post_src);
                    }
                    exec.graph.add_pass({.name = "luminance",
                                         .kind = GraphPassKind::Render,
                                         .reads = std::move(reads),
                                         .writes = {lvl}},
                                        [&exec, &scene, is_last](const detail::GraphContext&) {
                                            if (!is_last) {
                                                return;
                                            }
                                            exec.brightness_staged = measure_brightness_staged(
                                                scene.post, exec.current_post_hdr(),
                                                exec.brightness_prev);
                                            exec.brightness_updated = true;
                                            exec.luminance = exec.brightness_staged.value;
                                        });
                    src = lvl;
                }
                brightness = next_b;
                break;
            }
            case PipelineStage::Glow: {
                if (!scene.post.glow) {
                    break;
                }
                const detail::GlowPlan plan =
                    detail::forward_glow_plan(scene.post, exec.display_w, exec.display_h);
                exec.glow_levels.resize(plan.count);
                for (std::size_t i = 0; i < plan.count; ++i) {
                    const detail::PostSize sz = plan.sizes.at(i);
                    const GraphResource h =
                        exec.graph.transient("glow_h", sw_color_shape(SwFormat::Rgba16Float, sz));
                    const GraphResource v =
                        exec.graph.transient("glow", sw_color_shape(SwFormat::Rgba16Float, sz));
                    const detail::ForwardPass kind =
                        i == 0 ? detail::ForwardPass::GlowFirst : detail::ForwardPass::GlowNext;
                    exec.graph.add_pass(
                        {.name = "glow_h",
                         .kind = GraphPassKind::Render,
                         .reads = {i == 0 ? post_src : glow_lvls.back()},
                         .writes = {h}},
                        [&exec, &scene, i, sz, kind](const detail::GraphContext&) {
                            detail::run_forward_glow_pass(
                                detail::forward_post_uniforms(scene.post, kind, sz.width, sz.height,
                                                              exec.display_w, exec.display_h, 0, 0,
                                                              true),
                                i == 0 ? exec.current_post_hdr() : exec.glow_levels.at(i - 1),
                                exec.glow_horiz, exec.luminance);
                        });
                    std::vector<GraphResource> reads{h};
                    if (brightness != kNoRes) {
                        reads.push_back(brightness);
                    }
                    exec.graph.add_pass({.name = "glow",
                                         .kind = GraphPassKind::Render,
                                         .reads = std::move(reads),
                                         .writes = {v}},
                                        [&exec, &scene, i, sz, kind](const detail::GraphContext&) {
                                            detail::run_forward_glow_pass(
                                                detail::forward_post_uniforms(
                                                    scene.post, kind, sz.width, sz.height,
                                                    exec.display_w, exec.display_h, 0, 0, false),
                                                exec.glow_horiz, exec.glow_levels.at(i),
                                                exec.luminance);
                                        });
                    glow_lvls.push_back(v);
                }
                break;
            }
            case PipelineStage::Tonemap: {
                std::vector<GraphResource> tm_reads{post_src};
                tm_reads.insert(tm_reads.end(), glow_lvls.begin(), glow_lvls.end());
                if (brightness != kNoRes) {
                    tm_reads.push_back(brightness);
                }
                exec.graph.add_pass(
                    {.name = "tonemap",
                     .kind = GraphPassKind::Render,
                     .reads = std::move(tm_reads),
                     .writes = {tonemap_dst}},
                    [this, &exec, &scene](const detail::GraphContext&) {
                        const detail::HdrImage& hdr = exec.current_post_hdr();
                        const Image none;
                        const Image* lut = &none;
                        if (scene.post.adjustments &&
                            scene.post.color_correction != TextureId::None) {
                            lut = &find(scene.post.color_correction)->image();
                        }
                        Image& dst = exec.post_tonemap ? exec.ldr : *exec.frame_target;
                        if (exec.post_tonemap) {
                            dst.width = exec.display_w;
                            dst.height = exec.display_h;
                            dst.pixels.resize(std::size_t{exec.display_w} * exec.display_h * 4);
                        }
                        detail::run_forward_tonemap_pass(
                            detail::forward_post_uniforms(scene.post, detail::ForwardPass::Tonemap,
                                                          dst.width, dst.height, dst.width,
                                                          dst.height, lut->width, lut->height),
                            hdr, exec.glow_levels, *lut, dst, exec.luminance);
                    });
                if (exec.post_tonemap) {
                    add_effect_graph_passes(exec, scene, EffectCallback::PostTonemap, ldr_res,
                                            kNoRes, kNoRes, false, false);
                    exec.graph.add_pass({.name = "tonemap_blit",
                                         .kind = GraphPassKind::Copy,
                                         .reads = {ldr_res},
                                         .writes = {frame_res}},
                                        [&exec](const detail::GraphContext&) {
                                            *exec.frame_target = std::move(exec.ldr);
                                        });
                }
                break;
            }
            default:
                break;
            }
        }
    }

    void add_compat_post_graph_passes(FrameExec& exec, const Scene3D& scene,
                                      detail::GraphResource post_world_res,
                                      detail::GraphResource frame_res,
                                      detail::GraphResource ldr_res) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        if (!exec.world_active) {
            exec.graph.add_pass({.name = "compat_clear",
                                 .kind = GraphPassKind::Render,
                                 .reads = {},
                                 .writes = {post_world_res}},
                                [this, &exec](const detail::GraphContext&) {
                                    exec.compat_world.width = exec.display_w;
                                    exec.compat_world.height = exec.display_h;
                                    exec.compat_world.pixels.resize(std::size_t{exec.display_w} *
                                                                    exec.display_h * 4);
                                    clear_image(exec.compat_world, frame_.clear);
                                });
        }
        if (exec.compat_effects) {
            add_effect_graph_passes(exec, scene, EffectCallback::PostUpscale, post_world_res,
                                    kNoRes, kNoRes, false, false);
        }
        const GraphResource present = exec.post_tonemap ? ldr_res : frame_res;
        if (exec.post) {
            const auto sizes = detail::glow_sizes(exec.display_w, exec.display_h);
            GraphResource glowed = kNoRes;
            if (scene.post.glow) {
                std::array<GraphResource, detail::kGlowLevels> down{};
                down[0] = exec.graph.transient("glow down 0",
                                               sw_color_shape(SwFormat::Rgba8Unorm, sizes[0]));
                exec.graph.add_pass({.name = "glow filter",
                                     .kind = GraphPassKind::Render,
                                     .reads = {post_world_res},
                                     .writes = {down[0]}},
                                    [&exec, &scene, sizes](const detail::GraphContext&) {
                                        const Image none;
                                        exec.compat_glow[0].width = sizes[0].width;
                                        exec.compat_glow[0].height = sizes[0].height;
                                        detail::run_post_pass(
                                            detail::post_uniforms(scene.post,
                                                                  detail::PostPass::GlowFilter,
                                                                  sizes[0].width, sizes[0].height),
                                            exec.compat_world, none, none, exec.compat_glow[0]);
                                    });
                for (std::size_t i = 1; i < detail::kGlowLevels; ++i) {
                    const detail::PostSize sz = sizes.at(i);
                    down.at(i) = exec.graph.transient("glow down " + std::to_string(i),
                                                      sw_color_shape(SwFormat::Rgba8Unorm, sz));
                    exec.graph.add_pass(
                        {.name = "glow downsample",
                         .kind = GraphPassKind::Render,
                         .reads = {down.at(i - 1)},
                         .writes = {down.at(i)}},
                        [&exec, &scene, i, sz](const detail::GraphContext&) {
                            const Image none;
                            exec.compat_glow.at(i).width = sz.width;
                            exec.compat_glow.at(i).height = sz.height;
                            detail::run_post_pass(
                                detail::post_uniforms(scene.post, detail::PostPass::GlowDownsample,
                                                      sz.width, sz.height),
                                exec.compat_glow.at(i - 1), none, none, exec.compat_glow.at(i));
                        });
                }
                glowed = down.back();
                for (std::size_t i = detail::kGlowLevels - 1; i-- > 0;) {
                    const detail::PostSize sz = sizes.at(i);
                    const GraphResource up = exec.graph.transient(
                        "glow up " + std::to_string(i), sw_color_shape(SwFormat::Rgba8Unorm, sz));
                    exec.graph.add_pass(
                        {.name = "glow upsample",
                         .kind = GraphPassKind::Render,
                         .reads = {glowed},
                         .writes = {up}},
                        [&exec, &scene, i, sz](const detail::GraphContext&) {
                            const Image none;
                            detail::run_post_pass(
                                detail::post_uniforms(scene.post, detail::PostPass::GlowUpsample,
                                                      sz.width, sz.height),
                                exec.compat_glow.at(i + 1), none, none, exec.compat_glow.at(i));
                        });
                    glowed = up;
                }
            }
            std::vector<GraphResource> reads{post_world_res};
            if (glowed != kNoRes) {
                reads.push_back(glowed);
            }
            exec.graph.add_pass(
                {.name = "post",
                 .kind = GraphPassKind::Render,
                 .reads = std::move(reads),
                 .writes = {present}},
                [this, &exec, &scene](const detail::GraphContext&) {
                    const Image none;
                    const Image* lut = &none;
                    if (scene.post.adjustments && scene.post.color_correction != TextureId::None) {
                        lut = &find(scene.post.color_correction)->image();
                    }
                    Image& dst = exec.post_tonemap ? exec.ldr : *exec.frame_target;
                    if (exec.post_tonemap) {
                        dst.width = exec.display_w;
                        dst.height = exec.display_h;
                        dst.pixels.resize(std::size_t{exec.display_w} * exec.display_h * 4);
                    }
                    detail::run_post_pass(
                        detail::post_uniforms(scene.post, detail::PostPass::Post, dst.width,
                                              dst.height, lut->width, lut->height),
                        exec.compat_world, scene.post.glow ? exec.compat_glow[0] : none, *lut, dst);
                });
        } else {
            exec.graph.add_pass({.name = "compat_blit",
                                 .kind = GraphPassKind::Copy,
                                 .reads = {post_world_res},
                                 .writes = {present}},
                                [&exec](const detail::GraphContext&) {
                                    Image& dst = exec.post_tonemap ? exec.ldr : *exec.frame_target;
                                    dst = std::move(exec.compat_world);
                                });
        }
        if (exec.post_tonemap) {
            add_effect_graph_passes(exec, scene, EffectCallback::PostTonemap, ldr_res, kNoRes,
                                    kNoRes, false, false);
            exec.graph.add_pass(
                {.name = "tonemap_blit",
                 .kind = GraphPassKind::Copy,
                 .reads = {ldr_res},
                 .writes = {frame_res}},
                [&exec](const detail::GraphContext&) { *exec.frame_target = std::move(exec.ldr); });
        }
    }

    Result<void> execute_scene_frame(const Scene3D& scene) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        auto exec_ptr = std::make_unique<FrameExec>();
        FrameExec& exec = *exec_ptr;
        exec.capture = scene.capture.has_value();
        Texture* target_tex =
            exec.capture ? &textures_.at(scene.capture->atlas) : find(frame_.target);
        if (target_tex == nullptr) {
            return detail::unknown_texture(frame_.target);
        }
        exec.display_w = target_tex->desc.width;
        exec.display_h = exec.capture ? target_tex->desc.width : target_tex->desc.height;
        exec.frame_format =
            exec.capture ? SwFormat::Rgba8Unorm : sw_texture_format(target_tex->desc);
        exec.frame_target = exec.capture ? nullptr : &target_tex->image();
        exec.path_traced = !exec.capture && scene.path_trace.has_value();
        exec.forward = exec.path_traced || scene.method == RenderMethod::ForwardPlus;
        exec.effects = !exec.capture && !exec.path_traced && detail::uses_effects(scene);
        exec.compat_effects = !exec.forward && exec.effects;
        exec.post = !exec.forward && detail::post_processes(scene.post);
        exec.fsr2 = exec.forward && !exec.capture && !exec.path_traced && detail::uses_fsr2(scene);
        exec.fsr3 = exec.fsr2 && detail::uses_fsr3(scene);
        const std::array<std::uint32_t, 2> render_size_arr =
            exec.fsr2 ? detail::fsr2_render_size(scene, exec.display_w, exec.display_h)
                      : std::array{exec.display_w, exec.display_h};
        exec.scene_w = render_size_arr[0];
        exec.scene_h = render_size_arr[1];
        exec.render_pixels = std::size_t{exec.scene_w} * exec.scene_h;
        exec.has_meshes = !mesh_draws_.empty() || !cluster_jobs_.empty();
        exec.has_splats =
            (exec.forward || exec.capture) && !exec.path_traced && !scene.splats.clouds.empty();
        exec.has_geometry = exec.has_meshes || exec.has_splats;
        exec.post_tonemap = !exec.capture && !exec.path_traced && exec.effects &&
                            detail::has_effect_step(scene, EffectCallback::PostTonemap) &&
                            (exec.forward || exec.compat_effects);
        exec.world_active = exec.has_geometry || detail::sky_draws(scene) ||
                            (exec.forward && !exec.capture &&
                             (detail::uses_dof(scene.post) || exec.fsr2 ||
                              detail::uses_motion_blur(scene) || exec.effects)) ||
                            exec.compat_effects || exec.path_traced || exec.capture;
        if (!exec.world_active && !exec.forward && !exec.compat_effects && !exec.post) {
            forget(compositor_histories_, frame_.target);
            forget(hzb_histories_, frame_.target);
            clear_image(*exec.frame_target, frame_.clear);
            return {};
        }

        exec.view_projection = multiply(scene.projection, scene.camera);
        exec.deferred_sky = exec.forward || exec.effects;
        if (exec.fsr2) {
            const std::array<std::uint32_t, 4> sizes{exec.scene_w, exec.scene_h, exec.display_w,
                                                     exec.display_h};
            const std::string added = scene.fsr2 ? scene.fsr2->upscaler : std::string{};
            auto prepared = prepare_fsr2_state(frame_.target, sizes, exec.fsr3, added,
                                               exec.fsr2_existing, exec.fsr2_new_state);
            if (!prepared) {
                return prepared.error();
            }
            exec.fsr2_active =
                exec.fsr2_new_state != nullptr ? exec.fsr2_new_state.get() : exec.fsr2_existing;
            exec.fsr2_prev_clock = exec.fsr2_active->clock;
            exec.fsr2_prev_vp = exec.fsr2_active->view_projection;
            exec.fsr2_prev_jitter = exec.fsr2_active->jitter;
            exec.fsr2_next_clock = exec.fsr2_prev_clock;
            const std::uint32_t phases = detail::fsr2_phase_count(exec.scene_w, exec.display_w);
            exec.fsr2_next_clock.advance(phases);
            exec.fsr2_first_frame = exec.fsr2_next_clock.frames == 0;
            exec.fsr2_camera = Fsr2Camera{
                .jitter = detail::camera_jitter(exec.fsr2_next_clock.frames, phases, exec.scene_w,
                                                exec.scene_h),
                .previous = exec.fsr2_first_frame ? exec.view_projection : exec.fsr2_prev_vp,
                .velocity = &exec.velocity};
            exec.sky_jitter = exec.fsr2_camera.jitter;
        }

        exec.taa = exec.has_meshes && exec.forward && !exec.capture && !exec.path_traced &&
                   detail::uses_taa(scene);
        if (exec.taa) {
            if (const TaaHistory* existing = find_state(taa_histories_, frame_.target);
                existing != nullptr && existing->color.width == exec.scene_w &&
                existing->color.height == exec.scene_h) {
                exec.taa_was_primed = existing->primed;
                exec.taa_prev_frames = existing->frames;
                exec.taa_prev_vp = existing->view_projection;
                exec.taa_prev_color = existing->color;
                exec.taa_prev_velocity = existing->velocity;
            }
            exec.sky_jitter = detail::taa_jitter(exec.taa_prev_frames, exec.scene_w, exec.scene_h);
        } else if (!exec.has_geometry && !exec.capture && detail::uses_taa(scene)) {
            exec.taa_reset_primed = true;
        }

        exec.ssao = exec.has_meshes && exec.forward && detail::uses_ssao(scene);
        const bool ssr_requested = exec.has_meshes && exec.forward && detail::uses_ssr(scene);
        if (exec.has_meshes && exec.forward && !exec.path_traced) {
            exec.traced_lights = detail::ray_shadow_lights(scene);
            exec.ray_gi_opt = detail::ray_gi(scene);
            exec.ray_occlusion_opt = detail::ray_occlusion(scene);
            exec.ray_reflection_opt = ssr_requested ? detail::ray_reflection(scene) : std::nullopt;
            exec.sdfgi = !exec.capture && scene.sdfgi.enabled;
            exec.many_lights_opt = (!exec.capture && has_clustered_lights(scene))
                                       ? detail::many_lights(scene)
                                       : std::nullopt;
        }
        exec.has_rays = !exec.traced_lights.empty() || exec.ray_occlusion_opt.has_value() ||
                        exec.ray_reflection_opt.has_value() || exec.ray_gi_opt.has_value() ||
                        exec.many_lights_opt.has_value();
        exec.ssr = ssr_requested && !exec.ray_reflection_opt.has_value();
        if (exec.ssr) {
            const detail::PostSize ssr_sz =
                detail::ssr_plan(scene.ssr.settings, exec.scene_w, exec.scene_h).size;
            if (const SsrHistory* existing = find_state(ssr_histories_, frame_.target);
                existing != nullptr && existing->image.width == ssr_sz.width &&
                existing->image.height == ssr_sz.height) {
                exec.ssr_was_primed = existing->primed;
                exec.ssr_prev_image = existing->image;
                exec.ssr_prev_camera = existing->camera;
            }
        }

        exec.has_gen = exec.has_meshes && exec.forward && !exec.capture && !exec.path_traced &&
                       detail::uses_frame_generation(scene, frame_.target);
        if (exec.has_gen) {
            if (const FrameGenerationState* existing =
                    find_state(frame_generation_states_, frame_.target);
                existing != nullptr) {
                exec.gen_was_primed = existing->primed;
                exec.gen_prev_vp = existing->view_projection;
            }
        }
        const bool blur =
            exec.forward && !exec.capture && !exec.path_traced && detail::uses_motion_blur(scene);
        exec.has_blur = exec.has_meshes && blur;
        if (blur) {
            if (const MotionBlurState* existing = find_state(motion_blur_states_, frame_.target);
                existing != nullptr) {
                exec.blur_was_primed = existing->primed;
                exec.blur_prev_vp = existing->view_projection;
            }
        }
        exec.motion = exec.has_meshes && exec.forward &&
                      (exec.taa || exec.fsr2 || exec.has_gen || exec.has_blur);
        exec.effect_normals = exec.has_meshes && detail::effects_need_normals(scene);
        exec.has_prepass = exec.ssao || exec.ssr || exec.motion || exec.has_rays || exec.sdfgi ||
                           exec.effect_normals;
        exec.subsurface = exec.has_meshes && exec.forward && detail::uses_subsurface(scene) &&
                          scene_has_subsurface_draw(scene);
        exec.blending = exec.has_meshes && exec.forward && detail::uses_mesh_blend(scene) &&
                        scene_has_blend_draw(scene);
        const bool any_rays = exec.has_rays || exec.sdfgi;
        const bool any_cluster_hzb =
            std::ranges::any_of(cluster_jobs_, [&](const SoftwareClusterJob& job) {
                const detail::MeshPassClusterProtection protection =
                    detail::mesh_pass_cluster_protection(scene, job.layers,
                                                         job.material.transparency);
                return !protection.block_hzb && !protection.keep_all_clusters &&
                       job.view.enable_culling && (job.layers & scene.camera_layer_mask) != 0 &&
                       job.material.transparency != Transparency::Alpha &&
                       job.material.shader == ShaderId::None &&
                       job.shadows != ShadowCasting::DoubleSided &&
                       job.shadows != ShadowCasting::ShadowsOnly;
            });
        const bool any_ordinary_hzb =
            std::ranges::any_of(mesh_draws_, [&](const detail::MeshDraw& draw) {
                return detail::ordinary_hzb_eligible(scene, draw, false);
            });
        exec.hzb_active = !exec.capture && !exec.path_traced && exec.has_meshes && !any_rays &&
                          (any_cluster_hzb || any_ordinary_hzb) &&
                          !retired_.contains(frame_.target);
        if (exec.hzb_active) {
            if (const HzbHistory* existing = find_state(hzb_histories_, frame_.target);
                existing != nullptr && existing->width == exec.scene_w &&
                existing->height == exec.scene_h) {
                exec.hzb_staged = *existing;
                if (exec.hzb_staged.primed &&
                    exec.hzb_staged.origin_revision != scene.hzb_origin_revision) {
                    exec.hzb_staged.primed = false;
                }
            }
        }
        const bool cluster_pass2_ran = exec.hzb_active && exec.hzb_staged.primed && any_cluster_hzb;
        const bool ordinary_pass2_ran =
            exec.hzb_active && exec.hzb_staged.primed && any_ordinary_hzb;
        const bool any_pass2_ran = cluster_pass2_ran || ordinary_pass2_ran;
        if (const auto found = exposure_histories_.find(frame_.target);
            found != exposure_histories_.end()) {
            exec.brightness_prev = found->second;
        }
        exec.luminance = 1.0F;

        const detail::PostSize render_size{.width = exec.scene_w, .height = exec.scene_h};
        const detail::PostSize display_size{.width = exec.display_w, .height = exec.display_h};
        const GraphResource frame_res = exec.graph.import("frame");
        const GraphResource screen_res = exec.graph.import("screen");
        if (exec.hzb_active) {
            exec.hzb_current_res = exec.graph.import("hzb_current");
            if (any_pass2_ran) {
                exec.hzb_previous_res = exec.graph.import("hzb_previous");
                exec.mesh_inputs.push_back(exec.hzb_previous_res);
            }
        }
        if (!cluster_jobs_.empty()) {
            exec.cluster_args_res = exec.graph.import("cluster_args");
            exec.mesh_inputs.push_back(exec.cluster_args_res);
        }
        if (exec.has_meshes) {
            exec.mesh_draws_res = exec.graph.import("mesh_draws");
            exec.mesh_inputs.push_back(exec.mesh_draws_res);
        }
        const GraphResource forward_world_res =
            exec.forward
                ? exec.graph.transient("forward_world",
                                       sw_color_shape(SwFormat::Rgba16Float, display_size, true))
                : kNoRes;
        const GraphResource fsr_color_res =
            exec.fsr2 ? exec.graph.transient(
                            "fsr_color", sw_color_shape(SwFormat::Rgba16Float, render_size, true))
                      : kNoRes;
        const GraphResource post_world_res =
            !exec.forward && (exec.post || exec.compat_effects)
                ? exec.graph.transient("post_world",
                                       sw_color_shape(SwFormat::Rgba8Unorm, display_size))
                : kNoRes;
        const GraphResource ldr_res =
            exec.post_tonemap
                ? exec.graph.transient("ldr", sw_color_shape(exec.frame_format, display_size))
                : kNoRes;
        const GraphResource depth_res =
            exec.world_active ? exec.graph.transient("scene_depth", sw_depth_shape(render_size))
                              : kNoRes;
        GraphResource scene_world_res = frame_res;
        GraphResource upscale_world_res = frame_res;
        if (exec.forward) {
            scene_world_res = exec.fsr2 ? fsr_color_res : forward_world_res;
            upscale_world_res = forward_world_res;
        } else if (exec.post || exec.compat_effects) {
            scene_world_res = post_world_res;
            upscale_world_res = post_world_res;
        }

        if (exec.effects) {
            prepare_effects_resources(exec.graph, scene, frame_.target, exec.scene_w, exec.scene_h,
                                      exec.display_w, exec.display_h);
        }

        GraphResource motion_res = kNoRes;
        if (exec.path_traced) {
            const GraphResource pd =
                exec.graph.transient("prepass_depth", sw_depth_shape(render_size));
            const GraphResource pn = exec.graph.transient(
                "prepass_normals", sw_color_shape(SwFormat::Rgba8Unorm, render_size));
            exec.graph.add_pass({.name = "path_prepass_clear",
                                 .kind = GraphPassKind::Render,
                                 .reads = {},
                                 .writes = {pd, pn}});
            exec.graph.add_pass({.name = "path_trace",
                                 .kind = GraphPassKind::Compute,
                                 .reads = {pd, pn},
                                 .writes = {scene_world_res, depth_res}},
                                [this, &exec, &scene](const detail::GraphContext&) {
                                    exec.world = path_trace(scene, frame_.target, exec.display_w,
                                                            exec.display_h);
                                });
        } else if (exec.world_active) {
            GraphResource prepass_depth_res = kNoRes;
            GraphResource prepass_normals_res = kNoRes;
            GraphResource fsr_vel_res = kNoRes;
            if (exec.fsr2) {
                fsr_vel_res = exec.graph.transient(
                    "fsr_velocity", sw_color_shape(SwFormat::Rg16Float, render_size));
            }
            for (const PipelineStage stage : scene.pipeline_order.stages) {
                if (stage == PipelineStage::Shadows && exec.has_geometry &&
                    !shadow_plan_for(exec, scene).passes.empty()) {
                    const GraphResource atlas = exec.graph.import("shadow_atlas");
                    exec.graph.add_pass({.name = "shadows",
                                         .kind = GraphPassKind::Render,
                                         .reads = exec.mesh_inputs,
                                         .writes = {atlas}},
                                        [this, &exec, &scene](const detail::GraphContext&) {
                                            run_shadow_passes(exec, scene);
                                        });
                    exec.mesh_inputs.push_back(atlas);
                }
                if (stage == PipelineStage::VolumetricFog && exec.has_geometry &&
                    detail::uses_volumetric_fog(scene)) {
                    const GraphResource history = exec.graph.import("fog_history");
                    auto reads = exec.mesh_inputs;
                    reads.push_back(history);
                    exec.graph.add_pass({.name = "volumetric_fog",
                                         .kind = GraphPassKind::Compute,
                                         .reads = std::move(reads),
                                         .writes = {history}},
                                        [this, &exec, &scene](const detail::GraphContext&) {
                                            run_fog_pass(exec, scene);
                                        });
                    exec.mesh_inputs.push_back(history);
                }
                if (!exec.has_prepass) {
                    continue;
                }
                if (stage == PipelineStage::Prepass) {
                    prepass_normals_res = exec.graph.transient(
                        "prepass_normals", sw_color_shape(SwFormat::Rgba8Unorm, render_size));
                    prepass_depth_res =
                        exec.graph.transient("prepass_depth", sw_depth_shape(render_size));
                    std::vector<GraphResource> pre_writes{prepass_normals_res, prepass_depth_res};
                    if (exec.motion) {
                        if (exec.taa) {
                            motion_res = exec.graph.import("taa_velocity");
                        } else if (exec.fsr2) {
                            motion_res = fsr_vel_res;
                        } else if (exec.has_gen) {
                            motion_res = exec.graph.import("gen_velocity");
                        } else {
                            motion_res = exec.graph.import("blur_velocity");
                        }
                        pre_writes.push_back(motion_res);
                    }
                    if (exec.has_gen) {
                        pre_writes.push_back(exec.graph.import("gen_prepared"));
                    }
                    exec.graph.add_pass(
                        {.name = "prepass",
                         .kind = GraphPassKind::Render,
                         .reads = exec.mesh_inputs,
                         .writes = pre_writes},
                        [this, &exec, &scene, any_pass2_ran](const detail::GraphContext&) {
                            if (exec.forward || exec.capture) {
                                exec.world = cleared_world(exec.scene_w, exec.scene_h);
                            }
                            run_prepass_pass1_exec(exec, scene);
                            if (!any_pass2_ran) {
                                finish_prepass_resolve_exec(exec, scene);
                            }
                        });
                    if (exec.hzb_current_res != kNoRes) {
                        if (any_pass2_ran) {
                            add_hzb_retest_graph_pass(exec, scene, prepass_depth_res, true,
                                                      cluster_pass2_ran, ordinary_pass2_ran);
                            exec.graph.add_pass({.name = "prepass_replay",
                                                 .kind = GraphPassKind::Render,
                                                 .reads = exec.mesh_inputs,
                                                 .writes = std::move(pre_writes)},
                                                [this, &exec, &scene](const detail::GraphContext&) {
                                                    run_prepass_replay_exec(exec, scene);
                                                    finish_prepass_resolve_exec(exec, scene);
                                                });
                        }
                        add_hzb_commit_graph_pass(exec, scene, prepass_depth_res, true);
                    }
                }
                if (stage == PipelineStage::Ssao && exec.ssao && !exec.ray_occlusion_opt) {
                    add_ssao_graph_passes(exec, scene, prepass_depth_res, prepass_normals_res,
                                          screen_res);
                }
                if (stage == PipelineStage::RayTracing && exec.has_rays) {
                    std::vector<GraphResource> ray_reads{prepass_depth_res, prepass_normals_res};
                    if (exec.motion && motion_res != kNoRes) {
                        ray_reads.push_back(motion_res);
                    }
                    exec.graph.add_pass({.name = "trace_rays",
                                         .kind = GraphPassKind::Compute,
                                         .reads = std::move(ray_reads),
                                         .writes = {screen_res}},
                                        [this, &exec, &scene](const detail::GraphContext&) {
                                            run_trace_rays_exec(exec, scene);
                                        });
                }
                if (stage == PipelineStage::Sdfgi && exec.sdfgi) {
                    exec.graph.add_pass({.name = "sdfgi",
                                         .kind = GraphPassKind::Compute,
                                         .reads = {prepass_depth_res, prepass_normals_res},
                                         .writes = {screen_res}},
                                        [this, &exec, &scene](const detail::GraphContext&) {
                                            run_sdfgi_exec(exec, scene);
                                        });
                }
            }
            if (!exec.has_prepass && exec.fsr2) {
                exec.graph.add_pass({.name = "fsr_clear_velocity",
                                     .kind = GraphPassKind::Render,
                                     .reads = {},
                                     .writes = {fsr_vel_res}},
                                    [&exec](const detail::GraphContext&) {
                                        exec.velocity.assign(exec.render_pixels * 2,
                                                             detail::kInvalidMotion);
                                    });
            }
            const GraphResource ssr_hist_res = exec.ssr ? exec.graph.import("ssr_history") : kNoRes;
            if (exec.ssr) {
                if (!exec.ssr_was_primed) {
                    add_color_graph_passes(exec, scene, scene_world_res, depth_res,
                                           prepass_normals_res, prepass_depth_res, screen_res,
                                           kNoRes, false, false, false, true);
                    exec.graph.add_pass({.name = "ssr_prime_keep",
                                         .kind = GraphPassKind::Render,
                                         .reads = {scene_world_res},
                                         .writes = {ssr_hist_res}},
                                        [&exec, &scene](const detail::GraphContext&) {
                                            keep_last_frame(scene, exec.world, exec.ssr_staged,
                                                            exec.ssr_seen);
                                            exec.world = std::move(exec.ssr_saved_sky);
                                            exec.lights->ssao[3] = 1.0F;
                                            exec.using_prime = false;
                                        });
                }
                add_ssr_graph_passes(exec, scene, prepass_depth_res, prepass_normals_res,
                                     screen_res, ssr_hist_res, scene_world_res);
            }
            add_color_graph_passes(exec, scene, scene_world_res, depth_res, prepass_normals_res,
                                   prepass_depth_res, screen_res,
                                   exec.has_prepass ? kNoRes : exec.hzb_current_res,
                                   cluster_pass2_ran, ordinary_pass2_ran, true, false);
            if (exec.taa) {
                const GraphResource c_last = exec.graph.import("taa_color_last");
                const GraphResource c_next = exec.graph.import("taa_color_next");
                const GraphResource v_last = exec.graph.import("taa_vel_last");
                if (exec.taa_was_primed) {
                    exec.graph.add_pass(
                        {.name = "taa resolve",
                         .kind = GraphPassKind::Render,
                         .reads = {scene_world_res, prepass_depth_res, motion_res, v_last, c_last},
                         .writes = {c_next}},
                        [&exec](const detail::GraphContext&) {
                            exec.taa_resolved.assign(exec.world.pixels.size(), 0.0F);
                            detail::run_taa(
                                detail::taa_uniforms(exec.world.width, exec.world.height),
                                {.color = exec.world.pixels,
                                 .depth = exec.prepass_depth,
                                 .velocity = exec.velocity,
                                 .last_velocity = exec.taa_prev_velocity,
                                 .history = exec.taa_prev_color.pixels},
                                exec.taa_resolved);
                        });
                    exec.graph.add_pass({.name = "taa copy",
                                         .kind = GraphPassKind::Copy,
                                         .reads = {c_next},
                                         .writes = {scene_world_res}},
                                        [&exec](const detail::GraphContext&) {
                                            exec.world.pixels = std::move(exec.taa_resolved);
                                            exec.taa_staged = {.frames = exec.taa_prev_frames + 1,
                                                               .view_projection =
                                                                   exec.view_projection,
                                                               .color = exec.world,
                                                               .velocity = exec.velocity,
                                                               .primed = true};
                                            exec.taa_updated = true;
                                        });
                } else {
                    exec.graph.add_pass({.name = "taa prime",
                                         .kind = GraphPassKind::Copy,
                                         .reads = {scene_world_res},
                                         .writes = {c_next}},
                                        [&exec](const detail::GraphContext&) {
                                            exec.taa_staged = {.frames = exec.taa_prev_frames + 1,
                                                               .view_projection =
                                                                   exec.view_projection,
                                                               .color = exec.world,
                                                               .velocity = exec.velocity,
                                                               .primed = true};
                                            exec.taa_updated = true;
                                        });
                }
            }
            if (exec.fsr2) {
                add_fsr_graph_passes(exec, scene, scene_world_res, depth_res, fsr_vel_res,
                                     upscale_world_res);
            }
            if (exec.ssr) {
                exec.graph.add_pass({.name = "ssr_keep_last_frame",
                                     .kind = GraphPassKind::Render,
                                     .reads = {scene_world_res},
                                     .writes = {ssr_hist_res}},
                                    [&exec, &scene](const detail::GraphContext&) {
                                        keep_last_frame(scene, exec.world, exec.ssr_staged,
                                                        exec.ssr_seen);
                                        exec.ssr_updated = true;
                                    });
            }
        }

        if (exec.capture) {
            const ProbeCapture cap = *scene.capture;
            const GraphResource probe_raw_res = exec.graph.import("probe_raw");
            exec.graph.add_pass({.name = "probe_capture",
                                 .kind = GraphPassKind::Copy,
                                 .reads = {forward_world_res},
                                 .writes = {probe_raw_res}},
                                [this, &exec, cap](const detail::GraphContext&) {
                                    const std::uint32_t size = exec.display_w;
                                    if (capture_raw_.size != size) {
                                        capture_raw_ = empty_cube(size);
                                    }
                                    const std::size_t face = std::size_t{cap.face} * size * size;
                                    for (std::size_t i = 0; i < std::size_t{size} * size; ++i) {
                                        capture_raw_.levels[0][face + i] = {
                                            detail::round_half(exec.world.pixels[i * 4]),
                                            detail::round_half(exec.world.pixels[(i * 4) + 1]),
                                            detail::round_half(exec.world.pixels[(i * 4) + 2]),
                                            1.0F};
                                    }
                                });
            if (cap.face + 1 == detail::kCubeFaces) {
                const GraphResource probe_atlas_res = exec.graph.import("probe_atlas");
                exec.graph.add_pass({.name = "probe_filter",
                                     .kind = GraphPassKind::Compute,
                                     .reads = {probe_raw_res},
                                     .writes = {probe_atlas_res}},
                                    [this, cap](const detail::GraphContext&) {
                                        Texture& atlas = textures_.at(cap.atlas);
                                        detail::cube_mipmaps(capture_raw_, true);
                                        atlas.cubes.at(cap.cube) = detail::filter_cube(
                                            capture_raw_, true, cap.ggx_samples);
                                    });
            }
        } else if (exec.forward) {
            add_forward_post_graph_passes(exec, scene, !exec.world_active, !exec.path_traced,
                                          forward_world_res, depth_res, motion_res, frame_res,
                                          ldr_res);
        } else if (exec.compat_effects || exec.post) {
            add_compat_post_graph_passes(exec, scene, post_world_res, frame_res, ldr_res);
        }

        Result<detail::CompiledGraph> compiled = exec.graph.compile();
        if (!compiled) {
            return compiled.error();
        }
        if (exec.effects) {
            bind_effects_frame(exec.graph, compiled.value(), scene);
        }
        exec.graph.execute_if(compiled.value(),
                              [&](std::uint32_t) { return !exec.error.has_value(); });
        if (exec.error) {
            if (exec.fsr2_reset_existing && exec.fsr2_existing != nullptr) {
                exec.fsr2_existing->clock = {};
                exec.fsr2_existing->view_projection = {};
                exec.fsr2_existing->jitter = {};
                exec.fsr2_existing->output.clear();
            }
            return *exec.error;
        }

        if (exec.effects) {
            commit_effects_histories(frame_.target, scene);
        } else {
            forget(compositor_histories_, frame_.target);
        }
        graph_report_ = exec.graph.report(compiled.value());
        if (exec.capture) {
            return {};
        }
        if (exec.hzb_active) {
            if (exec.hzb_updated) {
                hzb_history(frame_.target, exec.scene_w, exec.scene_h) = std::move(exec.hzb_staged);
            }
        } else {
            forget(hzb_histories_, frame_.target);
        }
        if (exec.fog_updated) {
            fog_state(frame_.target) = std::move(exec.fog_staged);
        }
        if (exec.taa_updated) {
            taa_history(frame_.target, exec.scene_w, exec.scene_h) = std::move(exec.taa_staged);
        } else if (exec.taa_reset_primed) {
            if (TaaHistory* existing = find_state(taa_histories_, frame_.target);
                existing != nullptr) {
                existing->primed = false;
            }
        }
        if (exec.ssr_updated) {
            ssr_history(frame_.target, scene.ssr.settings, exec.scene_w, exec.scene_h) =
                std::move(exec.ssr_staged);
        }
        if (exec.fsr2 && exec.fsr2_updated) {
            if (exec.fsr2_new_state != nullptr) {
                Fsr2State& dst = state_for(fsr2_states_, frame_.target);
                dst = std::move(*exec.fsr2_new_state);
                dst.clock = exec.fsr2_next_clock;
                dst.view_projection = exec.fsr2_next_vp;
                dst.jitter = exec.fsr2_next_jitter;
            } else if (exec.fsr2_existing != nullptr) {
                exec.fsr2_existing->clock = exec.fsr2_next_clock;
                exec.fsr2_existing->view_projection = exec.fsr2_next_vp;
                exec.fsr2_existing->jitter = exec.fsr2_next_jitter;
            }
        }
        if (exec.blur_updated) {
            motion_blur_state(frame_.target) = exec.blur_staged;
            blur_motion_ = std::move(exec.blur_motion_staged);
        } else if (exec.has_blur) {
            blur_motion_ = std::move(exec.blur_motion_staged);
        } else {
            blur_motion_.clear();
        }
        if (exec.gen_updated) {
            FrameGenerationState& dst = frame_generation_state(frame_.target);
            dst.prepared = std::move(exec.gen_staged.prepared);
            dst.prepared_now = exec.gen_staged.prepared_now;
            if (exec.gen_staged.kept_now) {
                dst.kept_width = exec.gen_staged.kept_width;
                dst.kept_height = exec.gen_staged.kept_height;
                dst.kept_depth = std::move(exec.gen_staged.kept_depth);
                dst.kept_motion = std::move(exec.gen_staged.kept_motion);
                dst.kept_now = true;
            }
        }
        if (exec.brightness_updated &&
            (frame_.target == TextureId::None || textures_.contains(frame_.target))) {
            exposure_histories_[frame_.target] = exec.brightness_staged;
        }
        return {};
    }

    struct DenoiseGuides {
        std::span<const float> depth;
        std::span<const float> normals;
        std::span<const float> motion;
    };

    void denoise_rays(const DenoiserInfo& info, const Scene3D& scene, std::uint32_t width,
                      std::uint32_t height, const DenoiseGuides& guides,
                      std::span<const NoisyPass, 5> passes) {
        const std::size_t pixels = std::size_t{width} * height;
        const auto four = [&](std::span<const float> values, std::size_t stride, std::size_t first,
                              std::size_t channels) {
            std::vector<float> out(pixels * 4, 0.0F);
            for (std::size_t at = 0; at < pixels; ++at) {
                for (std::size_t c = 0; c < channels; ++c) {
                    out[(at * 4) + c] = values[(at * stride) + first + c];
                }
            }
            return out;
        };
        std::vector<float> depth(guides.depth.begin(), guides.depth.end());
        std::vector<float> normals(guides.normals.begin(), guides.normals.end());
        std::vector<float> motion(guides.motion.begin(), guides.motion.end());
        std::array<std::vector<float>, 5> noisy;
        for (std::size_t i = 0; i < passes.size(); ++i) {
            const NoisyPass& pass = passes[i];
            if (pass.values != nullptr) {
                noisy.at(i) = four(*pass.values, pass.stride, pass.first, pass.channels);
            }
        }
        const auto texture = [&](std::vector<float>& values) {
            return values.empty()
                       ? NativeTexture{}
                       : NativeTexture{.width = width, .height = height, .pixels = values};
        };
        DenoiserState& state = denoiser_state(frame_.target);
        bool fresh = false;
        if (state.added != info.name || state.denoiser == nullptr) {
            state.denoiser = info.make();
            state.added = state.denoiser != nullptr ? info.name : std::string();
            state.failed = false;
            fresh = true;
        }
        if (state.denoiser == nullptr) {
            if (!state.failed) {
                log::warn("the denoiser made nothing; the rays light the frame as traced",
                          {{"denoiser", info.name}});
                state.failed = true;
            }
            return;
        }
        const DenoiseFrame frame{.device = {.backend = Backend::Software},
                                 .commands = nullptr,
                                 .width = width,
                                 .height = height,
                                 .depth = texture(depth),
                                 .normals = texture(normals),
                                 .motion = texture(motion),
                                 .shadows = {texture(noisy[0]), texture(noisy[1])},
                                 .occlusion = texture(noisy[2]),
                                 .reflections = texture(noisy[3]),
                                 .ambient_light = texture(noisy[4]),
                                 .reset = fresh || state.width != width || state.height != height,
                                 .projection = scene.projection,
                                 .camera = scene.camera};
        state.width = width;
        state.height = height;
        if (auto denoised = state.denoiser->denoise(frame); !denoised) {
            if (!state.failed) {
                log::warn("the denoiser failed; the rays light the frame as traced",
                          {{"denoiser", info.name}, {"error", denoised.error().message}});
                state.failed = true;
            }
            return;
        }
        for (std::size_t i = 0; i < passes.size(); ++i) {
            const NoisyPass& pass = passes[i];
            if (pass.values == nullptr) {
                continue;
            }
            for (std::size_t at = 0; at < pixels; ++at) {
                for (std::size_t c = 0; c < pass.channels; ++c) {
                    (*pass.values)[(at * pass.stride) + pass.first + c] =
                        detail::round_half(noisy.at(i)[(at * 4) + c]);
                }
            }
        }
    }

    DenoiserState& denoiser_state(TextureId target) { return state_for(denoiser_states_, target); }

    MotionBlurState& motion_blur_state(TextureId target) {
        return state_for(motion_blur_states_, target);
    }

    FrameGenerationState& frame_generation_state(TextureId target) {
        return state_for(frame_generation_states_, target);
    }

    static detail::FramePrepared still_frame(std::uint32_t width, std::uint32_t height,
                                             const Scene3D* scene, const Mat4* previous) {
        const std::size_t pixels = std::size_t{width} * height;
        const std::vector<float> depth(pixels, 0.0F);
        const std::vector<float> motion(pixels * 2, 0.0F);
        const Mat4 view_projection =
            scene != nullptr ? multiply(scene->projection, scene->camera) : detail::kNoCamera;
        return detail::prepare_frame_generation(
            {.width = width,
             .height = height,
             .depth = depth,
             .motion = motion,
             .reprojection = detail::reprojection(
                 view_projection, previous != nullptr ? *previous : view_projection),
             .camera = detail::frame_generation_camera(scene != nullptr ? scene->projection
                                                                        : detail::kNoCamera)},
            width, height);
    }

    void count_frame(const Image& shown) {
        FrameGenerationState* state = nullptr;
        for (auto& [id, kept] : frame_generation_states_) {
            if (id == frame_.target) {
                state = &kept;
            }
        }
        if (state == nullptr) {
            if (!frame_.scene || !detail::uses_frame_generation(*frame_.scene, frame_.target)) {
                return;
            }
            state = &frame_generation_state(frame_.target);
        }
        ++state->frames;
        const Scene3D* scene = frame_.scene ? &*frame_.scene : nullptr;
        if (!state->prepared_now) {
            state->prepared = still_frame(shown.width, shown.height, scene,
                                          state->primed ? &state->view_projection : nullptr);
        }
        state->prepared_now = false;
        if (!state->kept_now) {
            state->kept_width = 0;
            state->kept_height = 0;
            state->kept_depth.clear();
            state->kept_motion.clear();
        }
        state->kept_now = false;
        state->projection = scene != nullptr ? scene->projection : detail::kNoCamera;
        state->camera = scene != nullptr ? scene->camera : detail::kNoCamera;
        state->primed = scene != nullptr;
        if (scene != nullptr) {
            state->view_projection = multiply(scene->projection, scene->camera);
        }
    }

    Result<void> prepare_fsr2_state(TextureId target, const std::array<std::uint32_t, 4>& sizes,
                                    bool fsr3, const std::string& added, Fsr2State*& existing_out,
                                    std::unique_ptr<Fsr2State>& new_out) {
        fsr3 = fsr3 && added.empty();
        existing_out = find_state(fsr2_states_, target);
        new_out.reset();
        if (existing_out != nullptr && existing_out->sizes == sizes && existing_out->fsr3 == fsr3 &&
            existing_out->added == added) {
            return {};
        }
        auto next = std::make_unique<Fsr2State>();
        next->sizes = sizes;
        next->fsr3 = fsr3;
        if (!added.empty()) {
            const std::optional<UpscalerInfo> info = find_upscaler(added);
            if (info && info->make_temporal) {
                next->temporal = info->make_temporal();
            }
            if (next->temporal == nullptr) {
                return make_error(ErrorCode::InvalidArgument,
                                  "temporal upscaler " + added + " made nothing");
            }
            next->added = added;
        }
        new_out = std::move(next);
        return {};
    }

    TaaHistory& taa_history(TextureId target, std::uint32_t width, std::uint32_t height) {
        for (auto& [id, history] : taa_histories_) {
            if (id == target) {
                if (history.color.width != width || history.color.height != height) {
                    history = TaaHistory{};
                }
                return history;
            }
        }
        return taa_histories_.emplace_back(target, TaaHistory{}).second;
    }

    HzbHistory& hzb_history(TextureId target, std::uint32_t width, std::uint32_t height) {
        for (auto& [id, history] : hzb_histories_) {
            if (id == target) {
                if (history.width != width || history.height != height) {
                    history = HzbHistory{};
                }
                return history;
            }
        }
        return hzb_histories_.emplace_back(target, HzbHistory{}).second;
    }

    std::vector<detail::PathMesh> path_meshes() {
        std::vector<detail::PathMesh> meshes;
        meshes.reserve(mesh_draws_.size());
        for (const detail::MeshDraw& draw : mesh_draws_) {
            const SoftwareMesh& mesh = find_mesh(draw.mesh);
            meshes.push_back({.draw = &draw,
                              .vertices = mesh.vertex_list(),
                              .triangles = mesh.triangles(draw.lod)});
        }
        return meshes;
    }

    void bind_path_textures(const Scene3D& scene, PathBindings& bindings,
                            std::uint64_t* key = nullptr) {
        const auto mix_in = [&](TextureId id) {
            if (key == nullptr) {
                return;
            }
            const Texture* found = id == TextureId::None ? nullptr : find(id);
            for (const std::uint64_t value :
                 {static_cast<std::uint64_t>(id), found != nullptr ? found->written : 0}) {
                *key = (*key ^ value) * 0x100000001B3ULL;
            }
        };
        for (const detail::MeshDraw& draw : mesh_draws_) {
            auto& slots = bindings.slots.emplace_back();
            const std::array<MaterialTexture, detail::kMeshTextures> textures =
                detail::mesh_texture_slots(draw.material);
            for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
                slots.at(slot) = bound(textures.at(slot).texture, textures.at(slot).repeat);
                mix_in(textures.at(slot).texture);
            }
        }
        bindings.sky_texture = bound(detail::sky_texture(scene.sky), true);
        bindings.radiance_texture = bound(detail::radiance_texture(scene), true);
        mix_in(detail::sky_texture(scene.sky));
        mix_in(detail::radiance_texture(scene));
    }

    static std::vector<std::uint32_t>
    cluster_slice_tri_ranks(std::span<const std::uint32_t> cut_counts,
                            std::span<const std::uint32_t> slice_counts,
                            std::span<const std::uint32_t> slice_offsets,
                            std::uint32_t slice_index_count, std::uint32_t capacity) {
        std::vector<std::uint32_t> ranks(slice_index_count / 3U, 0U);
        std::uint32_t cut_idx_base = 0U;
        for (std::size_t c = 0; c < slice_counts.size(); ++c) {
            const std::uint32_t sc = slice_counts[c];
            const std::uint32_t off = slice_offsets[c];
            if (sc > 0U && off != detail::kClusterInvalidOffset && off < capacity) {
                const std::uint32_t limit = std::min(sc, capacity - off);
                for (std::uint32_t k = 0U; k + 2U < limit; k += 3U) {
                    const std::uint32_t dst_tri = (off + k) / 3U;
                    if (dst_tri < ranks.size()) {
                        ranks[dst_tri] = (cut_idx_base + k) / 3U;
                    }
                }
            }
            cut_idx_base += cut_counts[c];
        }
        return ranks;
    }

    detail::MeshDraw
    make_cluster_draw(const SoftwareClusterMesh& data, std::span<const std::uint32_t> indices,
                      std::uint32_t base, std::uint32_t count, const SoftwareClusterJob& job,
                      ShadowCasting draw_shadows, MeshId sub_id, std::uint32_t tie_mesh = 0U,
                      std::vector<std::uint32_t> tri_ranks = {}, bool count_stats = true) {
        SoftwareMesh sub{.vertices = {},
                         .shared_vertices = data.vertices,
                         .indices = {indices.begin() + static_cast<std::ptrdiff_t>(base),
                                     indices.begin() + static_cast<std::ptrdiff_t>(base) +
                                         static_cast<std::ptrdiff_t>(count)},
                         .ranges = {{.first = 0, .count = count}},
                         .lod_distances = {},
                         .bounds = data.bounds,
                         .previous = {},
                         .moved = false,
                         .tie_mesh = tie_mesh,
                         .tri_ranks = std::move(tri_ranks)};
        frame_cluster_meshes_[sub_id] = std::move(sub);
        if (count_stats) {
            ++stats_.draws;
            stats_.triangles += count / 3;
        }
        return {.mesh = sub_id,
                .transform = job.transform,
                .material = job.material,
                .layers = job.layers,
                .shadows = draw_shadows,
                .previous = job.previous,
                .lod = 0};
    }

    void
    merge_expanded_draws(std::vector<std::pair<std::uint64_t, detail::MeshDraw>>& expanded_draws) {
        if (expanded_draws.empty()) {
            return;
        }
        std::vector<std::pair<std::uint64_t, detail::MeshDraw>> merged;
        merged.reserve(mesh_draws_.size() + expanded_draws.size());
        for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
            merged.emplace_back(mesh_draw_ordinals_[i], mesh_draws_[i]);
        }
        for (auto& entry : expanded_draws) {
            merged.push_back(entry);
        }
        std::stable_sort(merged.begin(), merged.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; });
        mesh_draws_.clear();
        mesh_draw_ordinals_.clear();
        mesh_draws_.reserve(merged.size());
        mesh_draw_ordinals_.reserve(merged.size());
        for (auto& [ordinal, draw] : merged) {
            mesh_draw_ordinals_.push_back(ordinal);
            mesh_draws_.push_back(draw);
        }
    }

    void expand_cluster_jobs_no_hzb() {
        if (cluster_jobs_.empty()) {
            return;
        }
        std::vector<std::pair<std::uint64_t, detail::MeshDraw>> expanded;
        expanded.reserve(cluster_jobs_.size());
        std::unordered_map<ClusterMeshId, bool> feedback_reset;
        for (const SoftwareClusterJob& job : cluster_jobs_) {
            const SoftwareClusterMesh* found = find_cluster_mesh(job.mesh);
            if (found == nullptr) {
                continue;
            }
            const SoftwareClusterMesh& data = *found;
            ClusterDrawView effective = job.view;
            if (job.shadows == ShadowCasting::ShadowsOnly ||
                job.shadows == ShadowCasting::DoubleSided ||
                job.material.shader != ShaderId::None) {
                effective.enable_culling = false;
                effective.cull_back_faces = false;
                effective.plane_count = 0;
            }
            const double max_extent = cluster_draw_max_extent(data.max_extent, effective.camera);
            const auto capacity = static_cast<std::uint32_t>(data.indices.size());
            const bool want_cut = job.shadows == ShadowCasting::On && effective.enable_culling;
            const std::uint32_t vis_base = want_cut ? capacity : 0U;
            const detail::ClusterCullUniforms uniforms = detail::make_cluster_cull_uniforms(
                data.group_count, data.cluster_count, capacity, 0U, vis_base, 0U, want_cut,
                max_extent, effective);
            const detail::ClusterCullOutput culled =
                detail::cull_clusters(data.groups, data.clusters, data.indices, uniforms, nullptr);
            if (!frame_.scene || !frame_.scene->capture) {
                if (const auto live_it = cluster_meshes_.find(job.mesh);
                    live_it != cluster_meshes_.end()) {
                    std::vector<std::uint32_t>& dst = live_it->second.feedback;
                    if (feedback_reset.try_emplace(job.mesh, true).second) {
                        dst.assign(live_it->second.group_count, 0U);
                    }
                    const std::size_t n = std::min(dst.size(), culled.group_feedback.size());
                    for (std::size_t g = 0; g < n; ++g) {
                        dst[g] = merge_cluster_feedback(dst[g], culled.group_feedback[g]);
                    }
                }
            }
            stats_.clusters_drawn += culled.clusters_drawn;
            stats_.clusters_culled += culled.clusters_culled;
            const bool any_culled = culled.clusters_culled > 0U;
            if (culled.vis_args[0] > 0U) {
                const auto vis_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                expanded.emplace_back(
                    job.ordinal,
                    make_cluster_draw(data, culled.out_indices, vis_base, culled.vis_args[0], job,
                                      (any_culled && job.shadows == ShadowCasting::On)
                                          ? ShadowCasting::Off
                                          : job.shadows,
                                      vis_id));
            }
            if (any_culled && job.shadows == ShadowCasting::On && culled.cut_args[0] > 0U) {
                const auto cut_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                expanded.emplace_back(
                    job.ordinal, make_cluster_draw(data, culled.out_indices, 0U, culled.cut_args[0],
                                                   job, ShadowCasting::ShadowsOnly, cut_id));
            }
        }
        merge_expanded_draws(expanded);
        cluster_jobs_.clear();
    }

    detail::HdrImage path_trace(const Scene3D& scene, TextureId target, std::uint32_t width,
                                std::uint32_t height) {
        expand_cluster_jobs_no_hzb();
        const std::vector<detail::PathMesh> meshes = path_meshes();
        detail::PathScene paths = detail::build_path_scene(scene, meshes, width, height,
                                                           detail::forward_clear(frame_.clear));
        apply_path_srgb(paths, meshes);
        PathBindings bindings;
        std::uint64_t key = detail::path_scene_key(paths);
        bind_path_textures(scene, bindings, &key);

        PathState& state = path_state(target);
        const std::size_t size = std::size_t{width} * height * 3;
        if (state.key != key || state.sums.size() != size) {
            state = PathState{.key = key, .samples = 0, .sums = std::vector<float>(size, 0.0F)};
        }
        const std::uint32_t samples =
            std::min(scene.path_trace.value_or(PathTrace3D{}).samples,
                     std::numeric_limits<std::uint32_t>::max() - state.samples);
        detail::trace_paths(paths, bindings, state.samples, samples, state.sums, pool_);
        state.samples += samples;

        detail::HdrImage world{.width = width, .height = height, .pixels = {}};
        world.pixels.resize(std::size_t{width} * height * 4);
        const float share = state.samples > 0 ? 1.0F / static_cast<float>(state.samples) : 0.0F;
        for (std::size_t i = 0; i < std::size_t{width} * height; ++i) {
            for (std::size_t c = 0; c < 3; ++c) {
                world.pixels[(i * 4) + c] = detail::round_half(state.sums[(i * 3) + c] * share);
            }
            world.pixels[(i * 4) + 3] = 1.0F;
        }
        return world;
    }

    PathState& path_state(TextureId target) { return state_for(path_states_, target); }

    FogState& fog_state(TextureId target) { return state_for(fog_states_, target); }

    void forget_taa_history(TextureId target) { forget(taa_histories_, target); }

    SsrHistory& ssr_history(TextureId target, const SsrSettings& settings, std::uint32_t width,
                            std::uint32_t height) {
        const detail::PostSize size = detail::ssr_plan(settings, width, height).size;
        for (auto& [id, history] : ssr_histories_) {
            if (id == target) {
                if (history.image.width != size.width || history.image.height != size.height) {
                    history = SsrHistory{};
                }
                return history;
            }
        }
        return ssr_histories_.emplace_back(target, SsrHistory{}).second;
    }

    detail::RestirState& restir_state(TextureId target) {
        return state_for(restir_states_, target);
    }

    detail::SdfgiState& sdfgi_state(TextureId target) { return state_for(sdfgi_states_, target); }

    void forget_ssr_history(TextureId target) { forget(ssr_histories_, target); }

    static void keep_last_frame(const Scene3D& scene, const detail::HdrImage& world,
                                SsrHistory& history, const detail::SsrCamera& camera) {
        history.image =
            detail::ssr_last_frame(scene.ssr.settings, world.width, world.height, world.pixels);
        history.camera = camera;
        history.primed = true;
    }

    template <typename Shade>
    void draw_mesh(const detail::MeshDraw& draw, const detail::MeshCameraUniforms& camera,
                   const detail::MeshSceneUniforms& lights, const detail::MeshMaps& maps,
                   std::span<float> buffer, const WorldTarget& target, const Shade& shade,
                   std::vector<ClipVertex>& corners, bool equal = false,
                   std::span<DepthTie> ties = {}, DepthTie draw_tie = {}, bool depth_test = true,
                   bool depth_write = true, DepthCompare depth_compare = DepthCompare::Less) {
        const Material3D& material = draw.material;
        const SoftwareMesh& mesh = find_mesh(draw.mesh);
        MeshShader shader{.material = &material,
                          .surface = surface_uniforms(material, draw.layers),
                          .scene = &lights,
                          .maps = &maps};
        const std::array<MaterialTexture, detail::kMeshTextures> slots =
            detail::mesh_texture_slots(material);
        for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
            shader.slots.at(slot) = bound(slots.at(slot).texture, slots.at(slot).repeat);
        }
        if ((shader.surface.options[0] & detail::kMeshLightmap) != 0) {
            if (const Texture* found = find(material.lightmap.texture); found != nullptr) {
                shader.lightmap = &found->floats;
            }
        }
        if (shader.surface.voxel_gi[0] > 0.0F) {
            shader.voxel_gi = shader.slots[5].level0();
        }
        if (material.shader != ShaderId::None) {
            shader.game = find_shader(material.shader);
            shader.game_uniforms =
                detail::spatial_uniforms(*frame_.scene, draw.transform, material, target.width(),
                                         target.height(), draw.previous);
        }
        const detail::MeshInstanceUniforms instance =
            detail::mesh_instance_uniforms(draw.transform, material, draw.previous);
        corners.clear();
        const std::vector<Vertex3D>& mesh_vertices = mesh.vertex_list();
        const bool moved = mesh.moved && mesh.previous.size() == mesh_vertices.size();
        const bool game_vertex = shader.game != nullptr && shader.game->vertex.has_value();
        std::vector<detail::GameCorner> game_now;
        std::vector<detail::Float3> game_before;
        if (game_vertex) {
            game_corners(shader, mesh, moved, game_now, game_before);
        }
        for (std::size_t i = 0; i < mesh_vertices.size(); ++i) {
            const Vertex3D& vertex = mesh_vertices[i];
            const detail::MeshCorner corner =
                game_vertex
                    ? detail::mesh_vertex(camera, instance, game_now[i], game_before[i])
                    : detail::mesh_vertex(camera, instance, vertex,
                                          moved ? mesh.previous[i].position : vertex.position);
            ClipVertex& out = corners.emplace_back();
            out.clip = corner.clip;
            std::size_t at = put_corner_varyings(out, corner);
            const auto put = [&](std::span<const float> values) {
                for (const float value : values) {
                    out.varying.at(at++) = value;
                }
            };
            put(corner.motion_clip);
            put(corner.previous_clip);
            put(vertex.position);
        }
        MeshRaster raster{.depth = buffer,
                          .stride = target.width(),
                          .viewport = {.width = target.width(), .height = target.height()},
                          .cull = material.cull,
                          .game = shader.game != nullptr ? &shader : nullptr,
                          .equal = equal,
                          .depth_test = depth_test,
                          .depth_write = depth_write,
                          .depth_compare = depth_compare,
                          .hash_scale = hash_scale(shader.surface),
                          .ties = ties,
                          .draw_tie = draw_tie};
        const auto shade_pixel = [&](const MeshFragment& fragment, std::size_t at) {
            return shade(shader, fragment, at);
        };
        const std::span<const std::uint32_t> triangles = mesh.triangles(draw.lod);
        for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
            const std::size_t tri = i / 3;
            raster.draw_tie.primitive =
                tri < mesh.tri_ranks.size() ? mesh.tri_ranks[tri] : static_cast<std::uint32_t>(tri);
            clip_and_draw(
                {corners[triangles[i]], corners[triangles[i + 1]], corners[triangles[i + 2]]},
                raster, shade_pixel);
        }
    }

    detail::MeshDraw cluster_job_shadow_draw(const SoftwareClusterJob& job) const {
        return {.mesh = static_cast<MeshId>(job.mesh),
                .transform = job.transform,
                .material = job.material,
                .layers = job.layers,
                .shadows = job.shadows,
                .previous = job.previous,
                .lod = 0};
    }

    static bool prepare_shadow_clip(const detail::ShadowPass& pass, const Mat4& transform,
                                    detail::ClusterShadowView& view, double extent) {
        if (transform[3] != 0.0F || transform[7] != 0.0F || transform[11] != 0.0F ||
            transform[15] != 1.0F || view.uses_fallback() || !view.clip.enabled ||
            view.clip.plane_count == 0U || view.clip.plane_count > view.clip.planes.size()) {
            return false;
        }
        double pad = 0.0;
        if (!compute_shadow_bias_clip_pad(pass, transform, view.scale, extent, pad)) {
            return false;
        }
        if (pad > 0.0) {
            for (std::size_t i = 0; i < view.clip.plane_count; ++i) {
                auto& plane = view.clip.planes.at(i);
                plane[3] = round_up_f32_shadow(static_cast<double>(plane[3]) + pad);
                if (!std::isfinite(plane[3])) {
                    return false;
                }
            }
        }
        return true;
    }

    static void reserve_shadow_cache(SoftwareShadowCache& cache, const SoftwareClusterMesh& data,
                                     std::size_t& remaining) {
        if (cache.attempted) {
            return;
        }
        cache.attempted = true;
        const std::uint64_t count = std::uint64_t{data.group_count} + data.cluster_count;
        if (count == 0U || count > remaining / sizeof(std::uint32_t)) {
            return;
        }
#ifdef SLASH_RENDER_TEST_HOOKS
        if (detail::software_shadow_probe != nullptr && detail::software_shadow_probe->deny_cache) {
            return;
        }
#endif
        const auto words = static_cast<std::size_t>(count);
        cache.words.reset(new (std::nothrow) std::uint32_t[words]);
        if (cache.words) {
            remaining -= words * sizeof(std::uint32_t);
#ifdef SLASH_RENDER_TEST_HOOKS
            if (detail::software_shadow_probe != nullptr) {
                detail::software_shadow_probe->allocated_bytes += words * sizeof(std::uint32_t);
            }
#endif
        }
    }

    void select_shadow_clusters(SoftwareClusterJob& job, const SoftwareClusterMesh& data,
                                const detail::ClusterShadowSelector& selector, bool capture,
                                std::size_t& remaining) {
        auto& cache = job.shadow_cache;
        const auto key = detail::make_cluster_shadow_cut_key(
            static_cast<std::uint64_t>(job.mesh),
            selector.view.uses_fallback() ? 0U : selector.view.clip.light, data.residency_revision,
            selector.view);
        if (cache.key == key) {
#ifdef SLASH_RENDER_TEST_HOOKS
            if (detail::software_shadow_probe != nullptr) {
                ++detail::software_shadow_probe->cache_hits;
            }
#endif
            return;
        }
        reserve_shadow_cache(cache, data, remaining);
#ifdef SLASH_RENDER_TEST_HOOKS
        if (detail::software_shadow_probe != nullptr) {
            ++detail::software_shadow_probe->selections;
            if (!cache.words) {
                ++detail::software_shadow_probe->streamed;
            }
        }
#endif
        const auto live = cluster_meshes_.find(job.mesh);
        std::span<std::uint32_t> feedback;
        if (!capture && live != cluster_meshes_.end()) {
            feedback = live->second.feedback;
        }
        for (std::size_t g = 0; g < data.group_count; ++g) {
            const auto word = selector.feedback(g);
            if (g < feedback.size()) {
                feedback[g] = merge_cluster_feedback(feedback[g], word);
            }
            if (cache.words) {
                cache.words[g] = word;
            }
        }
        if (!cache.words) {
            return;
        }
        const std::span<const std::uint32_t> cached{cache.words.get(), data.group_count};
        cache.count = 0;
        for (std::uint32_t c = 0; c < data.cluster_count; ++c) {
            const auto desc = std::span{data.clusters}.subspan(
                std::size_t{c} * detail::kClusterDescWords, detail::kClusterDescWords);
            if (selector.includes(desc, cached)) {
                cache.words[std::size_t{data.group_count} + cache.count++] = c;
            }
        }
        cache.key = key;
    }

    void draw_shadow_pass(const detail::ShadowPass& pass, std::vector<float>& atlas,
                          std::uint32_t size, const Scene3D& scene, bool capture,
                          std::size_t& remaining, ShadowPassScratch& scratch) {
        const auto rasterize_draw = [&](const detail::MeshDraw& draw,
                                        const std::vector<Vertex3D>& mesh_vertices,
                                        const std::span<const std::uint32_t> ordinary_triangles,
                                        const SoftwareClusterMesh* cluster_data,
                                        const SoftwareShadowRange* range) {
            if (mesh_vertices.empty()) {
                return;
            }
            const std::size_t index_count =
                cluster_data == nullptr ? ordinary_triangles.size() : cluster_data->indices.size();
            if (index_count == 0U) {
                return;
            }
            const Material3D& material = draw.material;
            const detail::MeshInstanceUniforms instance =
                detail::mesh_instance_uniforms(draw.transform, material);
            const detail::MeshSurfaceUniforms surface = surface_uniforms(material, draw.layers);
            const bool scissor = (surface.options[0] & detail::kMeshAlphaScissor) != 0;
            const MaterialTexture first = detail::mesh_texture_slots(material)[0];
            const Bound albedo = bound(first.texture, first.repeat);
            Material3D unturned = material;
            unturned.cull = CullMode::Back;
            MeshShader shader{.material = &unturned, .surface = surface};
            if (material.shader != ShaderId::None) {
                shader.game = find_shader(material.shader);
                shader.game_uniforms = detail::shadow_spatial_uniforms(pass, draw);
                const std::array<MaterialTexture, detail::kMeshTextures> slots =
                    detail::mesh_texture_slots(material);
                for (std::size_t slot = 0; slot < kSpatialShaderTextures; ++slot) {
                    shader.slots.at(slot) = bound(slots.at(slot).texture, slots.at(slot).repeat);
                }
            }
            const bool game_vertex = shader.game != nullptr && shader.game->vertex.has_value();
            const std::array<std::span<const std::byte>, 1> vertex_uniforms{
                std::as_bytes(std::span(&shader.game_uniforms, 1))};
            const ShaderVm::Textures vertex_textures =
                game_vertex ? game_textures(shader) : ShaderVm::Textures{};
            const auto fill_corner = [&](std::size_t i, ClipVertex& out) {
                const Vertex3D& vertex = mesh_vertices[i];
                out = {};
                if (shader.game == nullptr) {
                    out.clip = detail::shadow_vertex(pass.uniforms, instance, vertex);
                    out.varying[12] = (vertex.uv[0] * instance.uv1[0]) + instance.uv1[2];
                    out.varying[13] = (vertex.uv[1] * instance.uv1[1]) + instance.uv1[3];
                    for (std::size_t k = 0; k < 4; ++k) {
                        out.varying.at(14 + k) = static_cast<float>(vertex.rgba.at(k)) / 255.0F;
                    }
                    for (std::size_t k = 0; k < 3; ++k) {
                        out.varying.at(kObjectVaryings + k) = vertex.position.at(k);
                    }
                    return;
                }
                detail::MeshCorner corner;
                if (game_vertex) {
                    const detail::GameCorner evaluated =
                        eval_game_corner_vertex(shader, vertex, vertex_uniforms, vertex_textures);
                    corner = detail::mesh_vertex({}, instance, evaluated, evaluated.world);
                } else {
                    corner = detail::mesh_vertex({}, instance, vertex);
                }
                out.clip = detail::shadow_clip(
                    pass.uniforms, {corner.world[0], corner.world[1], corner.world[2], 1.0F});
                put_corner_varyings(out, corner);
            };
            const MeshRaster raster{.depth = atlas,
                                    .stride = size,
                                    .viewport = pass.rect,
                                    .cull = detail::shadow_cull(pass, draw),
                                    .game = shader.game != nullptr && scissor ? &shader : nullptr,
                                    .hash_scale = hash_scale(surface)};
            const auto keep = [&](const MeshFragment& fragment, std::size_t /*at*/) {
                if (!scissor) {
                    return true;
                }
                if (fragment.game) {
                    return !(fragment.game->albedo[3] < fragment.game->normal[3]);
                }
                const float u = fragment.varying(12);
                const float v = fragment.varying(13);
                return detail::shadow_keeps(
                    surface,
                    albedo.sample(u, v, fragment.uv_deriv[0], fragment.uv_deriv[1],
                                  fragment.uv_deriv[2], fragment.uv_deriv[3]),
                    {fragment.varying(14), fragment.varying(15), fragment.varying(16),
                     fragment.varying(17)},
                    fragment.alpha_hash);
            };
            if (++scratch.cache_stamp == 0U) {
                std::fill(scratch.corner_cache.begin(), scratch.corner_cache.end(),
                          ShadowCornerEntry{});
                scratch.cache_stamp = 1U;
            }
            const auto corner_at = [&](std::uint32_t idx) -> ClipVertex {
                const std::size_t slot = static_cast<std::size_t>(idx) & kShadowCornerCacheMask;
                ShadowCornerEntry& entry = scratch.corner_cache[slot];
                if (entry.stamp != scratch.cache_stamp || entry.vertex != idx) {
                    fill_corner(idx, entry.corner);
                    entry.vertex = idx;
                    entry.stamp = scratch.cache_stamp;
                }
                return entry.corner;
            };
            if (cluster_data == nullptr) {
                for (std::size_t i = 0; i + 2 < ordinary_triangles.size(); i += 3) {
                    clip_and_draw({corner_at(ordinary_triangles[i]),
                                   corner_at(ordinary_triangles[i + 1]),
                                   corner_at(ordinary_triangles[i + 2])},
                                  raster, keep);
                }
                return;
            }
            const auto& data = *cluster_data;
            const auto& cache = range->cache;
            const std::uint32_t count_to_check = cache.words ? cache.count : data.cluster_count;
            for (std::uint32_t i = 0; i < count_to_check; ++i) {
                const std::uint32_t c =
                    cache.words ? cache.words[std::size_t{data.group_count} + i] : i;
                const std::size_t at = static_cast<std::size_t>(c) * detail::kClusterDescWords;
                if (!cache.words && !range->selector.includes(std::span{data.clusters}.subspan(
                                        at, detail::kClusterDescWords))) {
                    continue;
                }
                if (range->clip_enabled) {
                    const std::array<float, 3> center{
                        slash::bit_cast<float>(data.clusters[at + 2U]),
                        slash::bit_cast<float>(data.clusters[at + 3U]),
                        slash::bit_cast<float>(data.clusters[at + 4U])};
                    const auto radius = slash::bit_cast<float>(data.clusters[at + 5U]);
                    const std::array<float, 3> apex{slash::bit_cast<float>(data.clusters[at + 6U]),
                                                    slash::bit_cast<float>(data.clusters[at + 7U]),
                                                    slash::bit_cast<float>(data.clusters[at + 8U])};
                    const std::array<float, 3> axis{
                        slash::bit_cast<float>(data.clusters[at + 9U]),
                        slash::bit_cast<float>(data.clusters[at + 10U]),
                        slash::bit_cast<float>(data.clusters[at + 11U])};
                    const auto cutoff = slash::bit_cast<float>(data.clusters[at + 12U]);
                    if (cluster_sphere_cone_culled(center, radius, apex, axis, cutoff,
                                                   range->selector.view.light_origin_local,
                                                   range->clip, false)) {
                        continue;
                    }
                }
                const std::uint32_t cluster_first = cluster_data->clusters[at + 0U];
                const std::uint32_t count = cluster_data->clusters[at + 1U];
                for (std::uint32_t k = 0; k + 2U < count; k += 3U) {
                    clip_and_draw(
                        {corner_at(cluster_data->indices[std::size_t{cluster_first} + k]),
                         corner_at(cluster_data->indices[std::size_t{cluster_first} + k + 1U]),
                         corner_at(cluster_data->indices[std::size_t{cluster_first} + k + 2U])},
                        raster, keep);
                }
            }
        };
        std::size_t draw_i = 0;
        std::size_t shadow_i = 0;
        while (draw_i < mesh_draws_.size() || shadow_i < cluster_jobs_.size()) {
            const bool take_ordinary =
                shadow_i >= cluster_jobs_.size() ||
                (draw_i < mesh_draws_.size() &&
                 mesh_draw_ordinals_[draw_i] <= cluster_jobs_[shadow_i].ordinal);
            if (take_ordinary) {
                const detail::MeshDraw& draw = mesh_draws_[draw_i++];
                if (frame_cluster_meshes_.contains(draw.mesh)) {
                    continue;
                }
                const SoftwareMesh& mesh = find_mesh(draw.mesh);
                if (!detail::shadow_pass_draws(pass, draw, mesh.bounds)) {
                    continue;
                }
                rasterize_draw(draw, mesh.vertex_list(), mesh.triangles(draw.lod), nullptr,
                               nullptr);
                continue;
            }
            auto& job = cluster_jobs_[shadow_i++];
            const SoftwareClusterMesh* found = find_cluster_mesh(job.mesh);
            if (found == nullptr || !found->vertices) {
                continue;
            }
            const SoftwareClusterMesh& data = *found;
            const detail::MeshDraw caster_draw = cluster_job_shadow_draw(job);
            if (!detail::shadow_pass_eligible(pass, caster_draw)) {
                continue;
            }
            auto& cache = job.shadow_cache;
            const auto* game =
                job.material.shader != ShaderId::None ? find_shader(job.material.shader) : nullptr;
            const bool displaced = job.material.shader != ShaderId::None &&
                                   (game == nullptr || game->vertex.has_value());
            detail::ClusterShadowView view;
            const auto extent = data.clip_extent();
            if (displaced) {
                view.fallback = detail::ClusterShadowFallback::VertexDisplacement;
            } else {
                if (!cache.scale) {
                    cache.scale = detail::analyze_cluster_shadow_scale(job.transform);
#ifdef SLASH_RENDER_TEST_HOOKS
                    if (detail::software_shadow_probe != nullptr) {
                        ++detail::software_shadow_probe->scale_analyses;
                    }
#endif
                }
                const auto* origin = pass.positional && pass.light < scene.lights.size()
                                         ? &scene.lights[pass.light].position
                                         : nullptr;
                view = detail::derive_cluster_shadow_view(pass, caster_draw, job.view.threshold,
                                                          origin, 0, extent, &*cache.scale);
            }
            const bool clip = prepare_shadow_clip(pass, job.transform, view, extent);
            const auto planes =
                std::span{view.clip.planes}.first(clip ? view.clip.plane_count : 0U);
            if (clip && data.has_hierarchy_bounds &&
                shadow_bounds_rejected(data.hierarchy_bounds, extent, planes)) {
                continue;
            }
            const detail::ClusterShadowSelector selector(data.groups, view, data.max_extent);
            select_shadow_clusters(job, data, selector, capture, remaining);
            if (cache.words && cache.count == 0) {
                continue;
            }
            SoftwareShadowRange range{.selector = selector, .cache = cache, .clip_enabled = clip};
            if (clip) {
                range.clip = make_cluster_fixed_params(
                    view.light_origin_local, 0.0F, 1.0F, 0.0F, 0.0F, view.scale.max_scale,
                    cluster_draw_max_extent(extent, view.light_origin_local), planes);
            }
            rasterize_draw(caster_draw, *data.vertices, {}, &data, &range);
        }
    }

    template <typename Shade>
    void clip_and_draw(const std::array<ClipVertex, 3>& triangle, const MeshRaster& raster,
                       const Shade& shade) const {
        std::vector<ClipVertex> polygon(triangle.begin(), triangle.end());
        std::vector<ClipVertex> clipped;
        const std::array<float (*)(const Float4&), 6> planes{
            [](const Float4& c) { return c[3] - c[2]; },
            [](const Float4& c) { return c[2]; },
            [](const Float4& c) { return (kGuardBand * c[3]) - c[0]; },
            [](const Float4& c) { return (kGuardBand * c[3]) + c[0]; },
            [](const Float4& c) { return (kGuardBand * c[3]) - c[1]; },
            [](const Float4& c) { return (kGuardBand * c[3]) + c[1]; }};
        for (const auto inside : planes) {
            if (std::ranges::all_of(polygon,
                                    [&](const ClipVertex& v) { return inside(v.clip) >= 0.0F; })) {
                continue;
            }
            clipped.clear();
            for (std::size_t i = 0; i < polygon.size(); ++i) {
                const ClipVertex& a = polygon[i];
                const ClipVertex& b = polygon[(i + 1) % polygon.size()];
                const float da = inside(a.clip);
                const float db = inside(b.clip);
                if (da >= 0.0F) {
                    clipped.push_back(a);
                }
                if ((da >= 0.0F) != (db >= 0.0F)) {
                    const float t = da / (da - db);
                    ClipVertex& mid = clipped.emplace_back();
                    for (std::size_t k = 0; k < 4; ++k) {
                        mid.clip.at(k) = a.clip.at(k) + ((b.clip.at(k) - a.clip.at(k)) * t);
                    }
                    for (std::size_t k = 0; k < a.varying.size(); ++k) {
                        mid.varying.at(k) =
                            a.varying.at(k) + ((b.varying.at(k) - a.varying.at(k)) * t);
                    }
                }
            }
            polygon.swap(clipped);
            if (polygon.size() < 3) {
                return;
            }
        }
        for (std::size_t i = 1; i + 1 < polygon.size(); ++i) {
            rasterize_mesh(polygon[0], polygon[i], polygon[i + 1], raster, shade);
        }
    }

    struct MeshScreenVertex {
        ScreenVertex at;
        float z = 0.0F;
        double inv_w = 0.0;
        const ClipVertex* source = nullptr;
    };

    static MeshScreenVertex to_mesh_screen(const ClipVertex& vertex,
                                           const detail::AtlasRect& viewport) {
        const float inv_w = 1.0F / vertex.clip[3];
        const double sx =
            ((static_cast<double>(vertex.clip[0] * inv_w) + 1.0) * 0.5 * viewport.width) +
            viewport.x;
        const double sy =
            ((1.0 - static_cast<double>(vertex.clip[1] * inv_w)) * 0.5 * viewport.height) +
            viewport.y;
        MeshScreenVertex out;
        out.at.x = std::llround(sx * kSubpixel);
        out.at.y = std::llround(sy * kSubpixel);
        out.z = vertex.clip[2] * inv_w;
        out.inv_w = static_cast<double>(inv_w);
        out.source = &vertex;
        return out;
    }

    template <typename Shade>
    void rasterize_mesh(const ClipVertex& va, const ClipVertex& vb, const ClipVertex& vc,
                        const MeshRaster& raster, const Shade& shade) const {
        const MeshScreenVertex a = to_mesh_screen(va, raster.viewport);
        MeshScreenVertex b = to_mesh_screen(vb, raster.viewport);
        MeshScreenVertex c = to_mesh_screen(vc, raster.viewport);
        std::int64_t area = edge(a.at, b.at, c.at.x, c.at.y);
        if (area == 0) {
            return;
        }
        const bool front = area > 0;
        if ((raster.cull == CullMode::Back && !front) ||
            (raster.cull == CullMode::Front && front)) {
            return;
        }
        if (!front) {
            std::swap(b, c);
            area = -area;
        }
        const std::int64_t half = kSubpixel / 2;
        const auto first = [&](std::int64_t low, std::uint32_t origin, std::uint32_t size) {
            return std::clamp<std::int64_t>((low - half + kSubpixel - 1) / kSubpixel, origin,
                                            std::int64_t{origin} + size);
        };
        const auto last = [&](std::int64_t high, std::uint32_t origin, std::uint32_t size) {
            return std::clamp<std::int64_t>(((high - half) / kSubpixel), std::int64_t{origin} - 1,
                                            std::int64_t{origin} + size - 1);
        };
        const detail::AtlasRect& view = raster.viewport;
        const std::int64_t x0 = first(std::min({a.at.x, b.at.x, c.at.x}), view.x, view.width);
        const std::int64_t x1 = last(std::max({a.at.x, b.at.x, c.at.x}), view.x, view.width);
        const std::int64_t y0 = first(std::min({a.at.y, b.at.y, c.at.y}), view.y, view.height);
        const std::int64_t y1 = last(std::max({a.at.y, b.at.y, c.at.y}), view.y, view.height);
        const bool top_left_a = top_left(b.at, c.at);
        const bool top_left_b = top_left(c.at, a.at);
        const bool top_left_c = top_left(a.at, b.at);
        const double area_px = static_cast<double>(area) / static_cast<double>(kSubpixel);
        const std::array<double, 3> dba_dx{static_cast<double>(b.at.y - c.at.y) / area_px,
                                           static_cast<double>(c.at.y - a.at.y) / area_px,
                                           static_cast<double>(a.at.y - b.at.y) / area_px};
        const std::array<double, 3> dba_dy{static_cast<double>(c.at.x - b.at.x) / area_px,
                                           static_cast<double>(a.at.x - c.at.x) / area_px,
                                           static_cast<double>(b.at.x - a.at.x) / area_px};
        const std::array<double, 3> iw{a.inv_w, b.inv_w, c.inv_w};
        const std::array<double, 3> uw{a.source->varying[12] * a.inv_w,
                                       b.source->varying[12] * b.inv_w,
                                       c.source->varying[12] * c.inv_w};
        const std::array<double, 3> vw{a.source->varying[13] * a.inv_w,
                                       b.source->varying[13] * b.inv_w,
                                       c.source->varying[13] * c.inv_w};
        const double duw_dx = (dba_dx[0] * uw[0]) + (dba_dx[1] * uw[1]) + (dba_dx[2] * uw[2]);
        const double dvw_dx = (dba_dx[0] * vw[0]) + (dba_dx[1] * vw[1]) + (dba_dx[2] * vw[2]);
        const double diw_dx = (dba_dx[0] * iw[0]) + (dba_dx[1] * iw[1]) + (dba_dx[2] * iw[2]);
        const double duw_dy = (dba_dy[0] * uw[0]) + (dba_dy[1] * uw[1]) + (dba_dy[2] * uw[2]);
        const double dvw_dy = (dba_dy[0] * vw[0]) + (dba_dy[1] * vw[1]) + (dba_dy[2] * vw[2]);
        const double diw_dy = (dba_dy[0] * iw[0]) + (dba_dy[1] * iw[1]) + (dba_dy[2] * iw[2]);
        const auto compute_uv_deriv = [&](const MeshFragment& frag) -> std::array<float, 4> {
            if (frag.total == 0.0) {
                return {};
            }
            const double inv_total = 1.0 / frag.total;
            const double u = ((frag.shares[0] * a.source->varying[12]) +
                              (frag.shares[1] * b.source->varying[12]) +
                              (frag.shares[2] * c.source->varying[12])) *
                             inv_total;
            const double v = ((frag.shares[0] * a.source->varying[13]) +
                              (frag.shares[1] * b.source->varying[13]) +
                              (frag.shares[2] * c.source->varying[13])) *
                             inv_total;
            return {static_cast<float>((duw_dx - (u * diw_dx)) * inv_total),
                    static_cast<float>((dvw_dx - (v * diw_dx)) * inv_total),
                    static_cast<float>((duw_dy - (u * diw_dy)) * inv_total),
                    static_cast<float>((dvw_dy - (v * diw_dy)) * inv_total)};
        };
        const auto depth_wins = [&](std::size_t at, float z) {
            if (!raster.depth_test) {
                return true;
            }
            if (raster.depth_compare == DepthCompare::Less) {
                if (z > raster.depth[at]) {
                    return true;
                }
                if (z == raster.depth[at]) {
                    if (raster.equal) {
                        return true;
                    }
                    if (!raster.ties.empty() && raster.draw_tie.valid && raster.ties[at].valid) {
                        return depth_tie_before(raster.draw_tie, raster.ties[at]);
                    }
                }
                return false;
            }
            return detail::depth_compare_passes(z, raster.depth[at], raster.depth_compare);
        };
        MeshFragment fragment{.corners = {a.source, b.source, c.source}, .front = front};
        if (raster.game != nullptr) {
            for (std::int64_t qy = y0 & ~std::int64_t{1}; qy <= y1; qy += 2) {
                for (std::int64_t qx = x0 & ~std::int64_t{1}; qx <= x1; qx += 2) {
                    std::array<MeshFragment, 4> quad{fragment, fragment, fragment, fragment};
                    std::array<bool, 4> drawn{};
                    std::array<float, 4> depths{};
                    for (std::size_t lane = 0; lane < 4; ++lane) {
                        const std::int64_t px = qx + static_cast<std::int64_t>(lane & 1U);
                        const std::int64_t py = qy + static_cast<std::int64_t>(lane >> 1U);
                        const std::int64_t cx = (px * kSubpixel) + half;
                        const std::int64_t cy = (py * kSubpixel) + half;
                        const std::int64_t wa = edge(b.at, c.at, cx, cy);
                        const std::int64_t wb = edge(c.at, a.at, cx, cy);
                        const std::int64_t wc = edge(a.at, b.at, cx, cy);
                        const double ba = static_cast<double>(wa) / static_cast<double>(area);
                        const double bb = static_cast<double>(wb) / static_cast<double>(area);
                        const double bc = static_cast<double>(wc) / static_cast<double>(area);
                        quad.at(lane).shares = {ba * a.inv_w, bb * b.inv_w, bc * c.inv_w};
                        quad.at(lane).total = quad.at(lane).shares[0] + quad.at(lane).shares[1] +
                                              quad.at(lane).shares[2];
                        quad.at(lane).uv_deriv = compute_uv_deriv(quad.at(lane));
                        const bool inside = px >= x0 && px <= x1 && py >= y0 && py <= y1 &&
                                            wa >= 0 && wb >= 0 && wc >= 0 &&
                                            (wa != 0 || top_left_a) && (wb != 0 || top_left_b) &&
                                            (wc != 0 || top_left_c);
                        if (!inside) {
                            continue;
                        }
                        depths.at(lane) = static_cast<float>((ba * a.z) + (bb * b.z) + (bc * c.z));
                        const std::size_t at = (static_cast<std::size_t>(py) * raster.stride) +
                                               static_cast<std::size_t>(px);
                        drawn.at(lane) = depth_wins(at, depths.at(lane));
                    }
                    if (!drawn[0] && !drawn[1] && !drawn[2] && !drawn[3]) {
                        continue;
                    }
                    game_surfaces(*raster.game, qx, qy, quad);
                    for (std::size_t lane = 0; lane < 4; ++lane) {
                        if (!drawn.at(lane) || !quad.at(lane).game) {
                            continue;
                        }
                        const std::size_t at =
                            (static_cast<std::size_t>(qy + static_cast<std::int64_t>(lane >> 1U)) *
                             raster.stride) +
                            static_cast<std::size_t>(qx + static_cast<std::int64_t>(lane & 1U));
                        if (shade(quad.at(lane), at) && raster.depth_write) {
                            raster.depth[at] = depths.at(lane);
                            if (!raster.ties.empty() && raster.draw_tie.valid) {
                                raster.ties[at] = raster.draw_tie;
                            }
                        }
                    }
                }
            }
            return;
        }
        for (std::int64_t py = y0; py <= y1; ++py) {
            for (std::int64_t px = x0; px <= x1; ++px) {
                const std::int64_t cx = (px * kSubpixel) + half;
                const std::int64_t cy = (py * kSubpixel) + half;
                const std::int64_t wa = edge(b.at, c.at, cx, cy);
                const std::int64_t wb = edge(c.at, a.at, cx, cy);
                const std::int64_t wc = edge(a.at, b.at, cx, cy);
                if (wa < 0 || wb < 0 || wc < 0 || (wa == 0 && !top_left_a) ||
                    (wb == 0 && !top_left_b) || (wc == 0 && !top_left_c)) {
                    continue;
                }
                const double ba = static_cast<double>(wa) / static_cast<double>(area);
                const double bb = static_cast<double>(wb) / static_cast<double>(area);
                const double bc = static_cast<double>(wc) / static_cast<double>(area);
                const auto z = static_cast<float>((ba * a.z) + (bb * b.z) + (bc * c.z));
                const std::size_t at =
                    (static_cast<std::size_t>(py) * raster.stride) + static_cast<std::size_t>(px);
                if (!depth_wins(at, z)) {
                    continue;
                }
                fragment.shares = {ba * a.inv_w, bb * b.inv_w, bc * c.inv_w};
                fragment.total = fragment.shares[0] + fragment.shares[1] + fragment.shares[2];
                fragment.uv_deriv = compute_uv_deriv(fragment);
                if (raster.hash_scale > 0.0F) {
                    fragment.alpha_hash =
                        hash_threshold(a, b, c, area, px, py, fragment, raster.hash_scale);
                }
                if (shade(fragment, at) && raster.depth_write) {
                    raster.depth[at] = z;
                    if (!raster.ties.empty() && raster.draw_tie.valid) {
                        raster.ties[at] = raster.draw_tie;
                    }
                }
            }
        }
    }

    static float hash_threshold(const MeshScreenVertex& a, const MeshScreenVertex& b,
                                const MeshScreenVertex& c, std::int64_t area, std::int64_t px,
                                std::int64_t py, const MeshFragment& fragment, float scale) {
        const std::int64_t half = kSubpixel / 2;
        const auto place = [&](std::int64_t x, std::int64_t y) {
            const std::int64_t cx = (x * kSubpixel) + half;
            const std::int64_t cy = (y * kSubpixel) + half;
            MeshFragment at = fragment;
            at.shares = {
                static_cast<double>(edge(b.at, c.at, cx, cy)) / static_cast<double>(area) * a.inv_w,
                static_cast<double>(edge(c.at, a.at, cx, cy)) / static_cast<double>(area) * b.inv_w,
                static_cast<double>(edge(a.at, b.at, cx, cy)) / static_cast<double>(area) *
                    c.inv_w};
            at.total = at.shares[0] + at.shares[1] + at.shares[2];
            return detail::Float3{at.varying(kObjectVaryings), at.varying(kObjectVaryings + 1),
                                  at.varying(kObjectVaryings + 2)};
        };
        const std::int64_t qx = px & ~std::int64_t{1};
        const std::int64_t qy = py & ~std::int64_t{1};
        const detail::Float3 corner = place(qx, qy);
        const detail::Float3 across = place(qx + 1, qy);
        const detail::Float3 down = place(qx, qy + 1);
        const detail::Float3 here{fragment.varying(kObjectVaryings),
                                  fragment.varying(kObjectVaryings + 1),
                                  fragment.varying(kObjectVaryings + 2)};
        return detail::alpha_hash_threshold(
            here, {across[0] - corner[0], across[1] - corner[1], across[2] - corner[2]},
            {down[0] - corner[0], down[1] - corner[1], down[2] - corner[2]}, scale);
    }

    static float hash_scale(const detail::MeshSurfaceUniforms& surface) {
        return (surface.options[0] & detail::kMeshAlphaHash) != 0
                   ? detail::same_bits<float>(surface.options[1])
                   : 0.0F;
    }

    static ShaderVm::Textures game_textures(const MeshShader& shader) {
        return textures_over(&shader.slots, kSpatialShaderTextures - 1);
    }

    static void game_corners(const MeshShader& shader, const SoftwareMesh& mesh, bool moved,
                             std::vector<detail::GameCorner>& now,
                             std::vector<detail::Float3>& before) {
        game_corners_vertices(shader, mesh.vertex_list(), &mesh.previous, moved, now, before);
    }

    static void set_game_corner_input(std::array<Float4, ShaderVm::kLocations>& in,
                                      const Vertex3D& vertex, const std::array<float, 3>& p,
                                      bool previous) {
        in.at(cpu_spatial::kCornerPosition) = {p[0], p[1], p[2], previous ? 1.0F : 0.0F};
        in.at(cpu_spatial::kCornerNormal) = {vertex.normal[0], vertex.normal[1], vertex.normal[2],
                                             0.0F};
        in.at(cpu_spatial::kCornerTangent) = vertex.tangent;
        in.at(cpu_spatial::kCornerUv) = {vertex.uv[0], vertex.uv[1], vertex.uv2[0], vertex.uv2[1]};
        for (std::size_t k = 0; k < 4; ++k) {
            in.at(cpu_spatial::kCornerColor).at(k) = static_cast<float>(vertex.rgba.at(k)) / 255.0F;
        }
    }

    static detail::GameCorner
    read_game_corner_output(const std::array<Float4, ShaderVm::kLocations>& out) {
        const auto take3 = [&](std::uint32_t location) {
            const Float4& value = out.at(location);
            return detail::Float3{value[0], value[1], value[2]};
        };
        const Float4& uv = out.at(cpu_spatial::kCornerOutUv);
        return {.world = take3(cpu_spatial::kCornerOutWorld),
                .normal = take3(cpu_spatial::kCornerOutNormal),
                .tangent = take3(cpu_spatial::kCornerOutTangent),
                .binormal = take3(cpu_spatial::kCornerOutBinormal),
                .uv = {uv[0], uv[1]},
                .uv2 = {uv[2], uv[3]},
                .color = out.at(cpu_spatial::kCornerOutColor)};
    }

    static detail::GameCorner
    eval_game_corner_vertex(const MeshShader& shader, const Vertex3D& vertex,
                            std::span<const std::span<const std::byte>> uniforms,
                            const ShaderVm::Textures& textures) {
        std::optional<ShaderVm>& program = shader.game->vertex;
        SLASH_ASSERT(program.has_value(), "the shader has a vertex()");
        if (!program.has_value()) {
            return {};
        }
        ShaderVm::Lanes lanes;
        lanes.count = 1U;
        set_game_corner_input(lanes.inputs[0], vertex, vertex.position, false);
        program->run(lanes, uniforms, textures);
        return read_game_corner_output(lanes.outputs[0]);
    }

    static void game_corners_vertices(const MeshShader& shader,
                                      const std::vector<Vertex3D>& mesh_vertices,
                                      const std::vector<Vertex3D>* previous_vertices, bool moved,
                                      std::vector<detail::GameCorner>& now,
                                      std::vector<detail::Float3>& before) {
        std::optional<ShaderVm>& program = shader.game->vertex;
        SLASH_ASSERT(program.has_value(), "the shader has a vertex()");
        if (!program.has_value()) {
            return;
        }
        ShaderVm& vm = *program;
        const std::array<std::span<const std::byte>, 1> uniforms{
            std::as_bytes(std::span(&shader.game_uniforms, 1))};
        const ShaderVm::Textures textures = game_textures(shader);
        const std::size_t count = mesh_vertices.size();
        now.assign(count, {});
        before.assign(count, {});
        for (const bool previous : {false, true}) {
            for (std::size_t first = 0; first < count; first += ShaderVm::kLanes) {
                ShaderVm::Lanes lanes;
                lanes.count = static_cast<std::uint32_t>(std::min(ShaderVm::kLanes, count - first));
                for (std::size_t lane = 0; lane < lanes.count; ++lane) {
                    const Vertex3D& vertex = mesh_vertices[first + lane];
                    const std::array<float, 3>& p =
                        previous && moved && previous_vertices != nullptr
                            ? (*previous_vertices)[first + lane].position
                            : vertex.position;
                    set_game_corner_input(lanes.inputs.at(lane), vertex, p, previous);
                }
                vm.run(lanes, uniforms, textures);
                for (std::size_t lane = 0; lane < lanes.count; ++lane) {
                    const auto& out = lanes.outputs.at(lane);
                    if (previous) {
                        const Float4& world = out.at(cpu_spatial::kCornerOutWorld);
                        before[first + lane] = {world[0], world[1], world[2]};
                        continue;
                    }
                    now[first + lane] = read_game_corner_output(out);
                }
            }
        }
    }

    static void surface_inputs(const MeshShader& shader, const MeshFragment& fragment,
                               std::int64_t x, std::int64_t y,
                               std::array<Float4, ShaderVm::kLocations>& in) {
        const bool flip = shader.material->cull == CullMode::Disabled && !fragment.front;
        const auto v = [&](std::size_t k) { return fragment.varying(k); };
        in.at(cpu_spatial::kWorld) = {v(0), v(1), v(2), flip ? 1.0F : 0.0F};
        in.at(cpu_spatial::kNormal) = {v(3), v(4), v(5), fragment.front ? 1.0F : 0.0F};
        in.at(cpu_spatial::kTangent) = {v(6), v(7), v(8), 0.0F};
        in.at(cpu_spatial::kBinormal) = {v(9), v(10), v(11), 0.0F};
        in.at(cpu_spatial::kUv) = {v(12), v(13), v(18), v(19)};
        in.at(cpu_spatial::kVertexColor) = {v(14), v(15), v(16), v(17)};
        in.at(cpu_spatial::kFragCoord) = {static_cast<float>(x) + 0.5F,
                                          static_cast<float>(y) + 0.5F, 0.0F, 1.0F};
    }

    static bool game_light(const MeshShader& shader, ShaderVm& module, const MeshFragment& fragment,
                           std::array<std::uint32_t, 2> at, const detail::GameLightInput& light,
                           detail::Float3& diffuse, detail::Float3& specular, float& alpha) {
        ShaderVm::Lanes lanes;
        auto& in = lanes.inputs[0];
        surface_inputs(shader, fragment, at[0], at[1], in);
        const auto with = [](const detail::Float3& v, float w) {
            return Float4{v[0], v[1], v[2], w};
        };
        in.at(cpu_spatial::kLightNormal) = with(light.normal, light.attenuation);
        in.at(cpu_spatial::kLightToward) = with(light.toward, light.directional ? 1.0F : 0.0F);
        in.at(cpu_spatial::kLightView) = with(light.view, light.specular_amount);
        in.at(cpu_spatial::kLightColor) = with(light.color, alpha);
        in.at(cpu_spatial::kLightAlbedo) = with(light.albedo, light.metallic);
        in.at(cpu_spatial::kLightDiffuse) = with(diffuse, light.roughness);
        in.at(cpu_spatial::kLightSpecular) = with(specular, 0.0F);
        const std::array<std::span<const std::byte>, 1> uniforms{
            std::as_bytes(std::span(&shader.game_uniforms, 1))};
        module.run(lanes, uniforms, game_textures(shader));
        if (lanes.discarded[0]) {
            return false;
        }
        const Float4& lit = lanes.outputs[0].at(cpu_spatial::kOutDiffuse);
        const Float4& shine = lanes.outputs[0].at(cpu_spatial::kOutSpecular);
        diffuse = {lit[0], lit[1], lit[2]};
        specular = {shine[0], shine[1], shine[2]};
        alpha = lit[3];
        return true;
    }

    static void game_surfaces(const MeshShader& shader, std::int64_t qx, std::int64_t qy,
                              std::array<MeshFragment, 4>& quad) {
        ShaderVm::Lanes lanes;
        lanes.count = 4;
        lanes.quad = true;
        for (std::size_t lane = 0; lane < 4; ++lane) {
            surface_inputs(shader, quad.at(lane), qx + static_cast<std::int64_t>(lane & 1U),
                           qy + static_cast<std::int64_t>(lane >> 1U), lanes.inputs.at(lane));
        }
        const std::array<std::span<const std::byte>, 1> uniforms{
            std::as_bytes(std::span(&shader.game_uniforms, 1))};
        const ShaderVm::Textures textures = game_textures(shader);
        shader.game->fragment.run(lanes, uniforms, textures);
        for (std::size_t lane = 0; lane < 4; ++lane) {
            if (lanes.discarded.at(lane)) {
                quad.at(lane).game.reset();
                continue;
            }
            const auto& out = lanes.outputs.at(lane);
            quad.at(lane).game = detail::GameSurface{.albedo = out.at(cpu_spatial::kOutAlbedo),
                                                     .material = out.at(cpu_spatial::kOutMaterial),
                                                     .emission = out.at(cpu_spatial::kOutEmission),
                                                     .normal = out.at(cpu_spatial::kOutNormal)};
        }
    }

    static detail::MeshPixel mesh_pixel(const MeshShader& shader, const MeshFragment& fragment,
                                        std::array<std::uint32_t, 2> at) {
        const std::array<float, 20> varying = fragment.varyings();
        const bool front = fragment.front;
        const auto take3 = [&](std::size_t k) {
            return detail::Float3{varying.at(k), varying.at(k + 1), varying.at(k + 2)};
        };
        detail::MeshPixel pixel{.x = at[0],
                                .y = at[1],
                                .world = take3(0),
                                .normal = take3(3),
                                .tangent = take3(6),
                                .binormal = take3(9),
                                .color = {varying[14], varying[15], varying[16], varying[17]},
                                .uv = {varying[12], varying[13]},
                                .front = front};
        if (shader.game == nullptr) {
            const bool is_eye_shell =
                (shader.surface.options[3] & detail::kMeshTerrain) == 0 &&
                shader.surface.look[0] > 1.5F && shader.surface.look[0] < 2.5F &&
                shader.surface.look_detail[3] < 0.5F && shader.scene != nullptr;
            detail::EyeRefractResult eye_refract{};
            if (is_eye_shell) {
                eye_refract = detail::eye_refract_uvs(
                    shader.surface,
                    {shader.scene->camera[0], shader.scene->camera[1], shader.scene->camera[2]},
                    pixel.world, pixel.normal, pixel.tangent, pixel.uv);
            }
            for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
                if (!detail::mesh_texture_needed(shader.surface, slot)) {
                    continue;
                }
                if (slot == 0 && is_eye_shell) {
                    pixel.texels.at(0) = shader.slots.at(0).sample(
                        eye_refract.sclera_uv[0], eye_refract.sclera_uv[1], 0.0F, 0.0F, 0.0F, 0.0F);
                    pixel.eye_iris_texel = shader.slots.at(0).sample(
                        eye_refract.iris_uv[0], eye_refract.iris_uv[1], 0.0F, 0.0F, 0.0F, 0.0F);
                    continue;
                }
                const std::array<float, 2> uv =
                    detail::mesh_texture_uv(shader.surface, slot, {varying[12], varying[13]});
                std::array<float, 2> uv_scale{1.0F, 1.0F};
                if (slot >= 3 && (shader.surface.options[3] & detail::kMeshTerrain) != 0) {
                    if ((shader.surface.options[3] & detail::kMeshTerrainVirtual) != 0) {
                        if (slot == 3 || slot == 7) {
                            uv_scale = {shader.surface.terrain_uv[0], shader.surface.terrain_uv[1]};
                        }
                    } else {
                        const float tiles = shader.surface.terrain_uv.at((slot - 3) % 4);
                        uv_scale = {tiles, tiles};
                    }
                }
                pixel.texels.at(slot) = shader.slots.at(slot).sample(
                    uv[0], uv[1], fragment.uv_deriv[0] * uv_scale[0],
                    fragment.uv_deriv[1] * uv_scale[1], fragment.uv_deriv[2] * uv_scale[0],
                    fragment.uv_deriv[3] * uv_scale[1]);
            }
        }
        if (shader.lightmap != nullptr) {
            pixel.lightmap = detail::lightmap_light(shader.surface, *shader.lightmap,
                                                    {varying[18], varying[19]});
        }
        pixel.voxel_gi = shader.voxel_gi;
        pixel.game = fragment.game;
        pixel.alpha_hash = fragment.alpha_hash;
        return pixel;
    }

    static std::optional<Float4> shade_mesh_pixel(const MeshShader& shader,
                                                  const MeshFragment& fragment,
                                                  std::array<std::uint32_t, 2> at,
                                                  Float4* subsurface = nullptr) {
        detail::MeshPixel pixel = mesh_pixel(shader, fragment, at);
        if (shader.game != nullptr && shader.game->light) {
            ShaderVm& module = *shader.game->light;
            pixel.game_light = [&](const detail::GameLightInput& light, detail::Float3& diffuse,
                                   detail::Float3& specular, float& alpha) {
                return game_light(shader, module, fragment, at, light, diffuse, specular, alpha);
            };
        }
        return detail::shade_mesh(shader.surface, *shader.scene, *shader.maps, pixel, subsurface);
    }

    static void write_mesh_pixel(const Material3D& material, bool blended, const Float4& color,
                                 const WorldTarget& target, std::size_t at) {
        Float4 src = color;
        if (target.bytes != nullptr) {
            src = {clamp01(color[0]), clamp01(color[1]), clamp01(color[2]), clamp01(color[3])};
        }
        target.store(at, blended ? blend(material.blend, src, target.load(at)) : src);
    }

    std::unordered_map<TextureId, Texture> textures_;
    std::unordered_map<TextureId, Texture> retired_;
    std::uint32_t next_texture_ = 1;
    std::size_t render_target_count_ = 0;
    std::unordered_map<MeshId, SoftwareMesh> meshes_;
    std::unordered_map<MeshId, SoftwareMesh> retired_meshes_;
    std::unordered_map<MeshId, SoftwareMesh> frame_cluster_meshes_;
    static constexpr std::uint32_t kFrameClusterMeshBase = 0x80000000U;
    std::uint32_t next_frame_cluster_mesh_ = kFrameClusterMeshBase;
    std::uint32_t next_mesh_ = 1;
    std::unordered_map<ClusterMeshId, SoftwareClusterMesh> cluster_meshes_;
    std::unordered_map<ClusterMeshId, SoftwareClusterMesh> retired_cluster_meshes_;
    std::uint32_t next_cluster_mesh_ = 1;
    std::vector<detail::MeshDraw> mesh_draws_;
    std::vector<std::uint64_t> mesh_draw_ordinals_;
    std::uint64_t next_draw_ordinal_ = 0;
    std::vector<SoftwareClusterJob> cluster_jobs_;
    std::optional<detail::RadianceKey> radiance_key_;
    detail::CubeImage radiance_;
    detail::CubeImage capture_raw_;
    detail::DecalAtlasCache decal_atlas_;
    std::vector<std::pair<TextureId, SsrHistory>> ssr_histories_;
    std::vector<std::pair<TextureId, TaaHistory>> taa_histories_;
    std::vector<std::pair<TextureId, CompositorHistory>> compositor_histories_;
    std::unique_ptr<EffectsFrame> effects_frame_;
    detail::FrameGraphReport graph_report_;
    std::vector<std::pair<TextureId, HzbHistory>> hzb_histories_;
    std::vector<std::pair<TextureId, Fsr2State>> fsr2_states_;
    std::vector<std::pair<TextureId, FogState>> fog_states_;
    std::vector<std::pair<TextureId, detail::SdfgiState>> sdfgi_states_;
    std::vector<std::pair<TextureId, detail::RestirState>> restir_states_;
    std::vector<std::pair<TextureId, PathState>> path_states_;
    std::vector<std::pair<TextureId, FrameGenerationState>> frame_generation_states_;
    std::vector<std::pair<TextureId, MotionBlurState>> motion_blur_states_;
    std::vector<float> blur_motion_;
    std::vector<std::pair<TextureId, DenoiserState>> denoiser_states_;
    std::uint64_t writes_ = 0;
    jobs::Pool* pool_ = nullptr;
    std::unordered_map<ShaderId, std::shared_ptr<SoftwareShader>> shaders_;
    std::unordered_map<ShaderId, std::shared_ptr<SoftwareShader>> retired_shaders_;
    std::uint32_t next_shader_ = 1;
    struct StoredMaterial {
        Material3D material;
        detail::MeshSurfaceUniforms surface;
        std::uint64_t texture_epoch = 0;
        bool has_textures = false;
    };
    [[nodiscard]] float current_frame_width() const {
        if (frame_.target != TextureId::None) {
            const auto it = textures_.find(frame_.target);
            if (it != textures_.end()) {
                return static_cast<float>(it->second.desc.width);
            }
        }
        if (frame_.scene && frame_.scene->capture) {
            const auto it = textures_.find(frame_.scene->capture->atlas);
            if (it != textures_.end()) {
                return static_cast<float>(it->second.desc.width);
            }
        }
        return 0.0F;
    }

    struct PersistentInstance {
        MeshId mesh = MeshId::None;
        MaterialId material = MaterialId::None;
        std::uint32_t slot_base = 0;
        std::uint32_t slot_count = 0;
        std::uint32_t layers = 1;
        ShadowCasting shadows = ShadowCasting::On;
        std::uint32_t lod = 0;
        float lod_bias = 1.0F;
        std::vector<Mat4> transforms;
        std::vector<Mat4> previous;
        bool dirty_uv = false;
    };
    std::unordered_map<MaterialId, StoredMaterial> materials_;
    std::uint32_t next_material_ = 1;
    std::unordered_map<MeshInstanceId, PersistentInstance> instances_;
    std::uint32_t next_instance_ = 1;
    detail::SlotAllocator persistent_slots_;
    std::uint64_t texture_epoch_ = 1;
    detail::CpuParticles particles_;
    std::vector<Vertex2D> particle_vertices_;
    std::unordered_map<TextureId, Brightness> exposure_histories_;
    std::optional<Brightness> retired_exposure_;
    bool in_frame_ = false;
    Frame frame_;
    std::vector<Vertex2D> vertices_;
    std::vector<Batch> batches_;
    bool break_batch_ = false;
    VsyncMode vsync_ = VsyncMode::Enabled;
    Stats stats_;
};

}

std::unique_ptr<RenderDevice> create_software_device(jobs::Pool* pool) {
    return std::make_unique<SoftwareDevice>(pool);
}

namespace detail {

#ifdef SLASH_RENDER_TEST_HOOKS
FrameGraphReport software_graph_report(const RenderDevice& device) {
    if (device.backend() != Backend::Software) {
        return {};
    }
    return static_cast<const SoftwareDevice&>(device).graph_report();
}
#endif

std::size_t software_hzb_history_count(const RenderDevice& device) noexcept {
    if (device.backend() != Backend::Software) {
        return 0;
    }
    return static_cast<const SoftwareDevice*>(&device)->hzb_history_count();
}

}

}
