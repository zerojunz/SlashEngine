
#include "checks.hpp"
#include "cluster_cull.hpp"
#include "compositor.hpp"
#include "cpu_particles.hpp"
#include "decal.hpp"
#include "forward_post.hpp"
#include "frame_generation.hpp"
#include "frame_graph.hpp"
#include "fsr2.hpp"
#include "fsr3.hpp"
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
#include "splats.hpp"
#include "ssao.hpp"
#include "ssr.hpp"
#include "subsurface.hpp"
#include "taa.hpp"
#include "volumetric_fog.hpp"
#include "yuv.hpp"

#include "slash/core/log.hpp"
#include "slash/render/denoiser.hpp"
#include "slash/render/device.hpp"
#include "slash/render/frame_generator.hpp"
#include "slash/render/image.hpp"
#include "slash/render/light.hpp"
#include "slash/render/material.hpp"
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
    bool has_base_bounds = false;
    double max_extent = 0.0;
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
    detail::ClusterCullUniforms uniforms{};
    std::vector<std::uint32_t> scratch;
    std::vector<std::uint32_t> out_indices;
    std::uint32_t vis2_base = 0;
    std::uint64_t clusters_pending = 0;
};

struct DepthTie {
    bool valid = false;
    int layer = 0;
    std::uint32_t mesh = 0;
    float depth = 0.0F;
    std::uint64_t ordinal = 0;
    std::uint32_t primitive = 0;
};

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
        return bytes != nullptr ? bytes->width : hdr->width;
    }
    [[nodiscard]] std::uint32_t height() const {
        return bytes != nullptr ? bytes->height : hdr->height;
    }
    [[nodiscard]] Float4 load(std::size_t pixel) const {
        Float4 color{};
        for (std::size_t i = 0; i < 4; ++i) {
            color.at(i) = bytes != nullptr
                              ? static_cast<float>(bytes->pixels[(pixel * 4) + i]) / 255.0F
                              : hdr->pixels[(pixel * 4) + i];
        }
        return color;
    }
    void store(std::size_t pixel, const Float4& color) const {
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
        if (in_frame_) {
            retired_[texture] = std::move(it->second);
        }
        textures_.erase(it);
        ++texture_epoch_;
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
        const auto id = static_cast<ClusterMeshId>(next_cluster_mesh_++);
        cluster_meshes_[id] = SoftwareClusterMesh{
            .vertices =
                std::make_shared<std::vector<Vertex3D>>(desc.vertices.begin(), desc.vertices.end()),
            .indices = {desc.indices.begin(), desc.indices.end()},
            .groups = detail::pack_cluster_groups(desc.groups),
            .clusters = detail::pack_cluster_descs(desc.clusters),
            .feedback = std::vector<std::uint32_t>(desc.groups.size(), 0U),
            .group_count = static_cast<std::uint32_t>(desc.groups.size()),
            .cluster_count = static_cast<std::uint32_t>(desc.clusters.size()),
            .bounds = bounds,
            .base_bounds = bounds,
            .has_base_bounds = has_base_bounds,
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
                    frame.scene->post, [&](TextureId id) { return usable(id); },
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
        if (frame_.scene && frame_.scene->capture) {
            draw_capture(*frame_.scene, *frame_.scene->capture);
            return {};
        }
        ++stats_.frames;
        Texture& drawn = *find(frame_.target);
        drawn.written = ++writes_;
        Image& target = drawn.image();
        const std::array<std::uint8_t, 4> clear = detail::to_rgba8(frame_.clear);
        for (std::size_t i = 0; i < target.pixels.size(); i += 4) {
            std::copy(clear.begin(), clear.end(),
                      target.pixels.begin() + static_cast<std::ptrdiff_t>(i));
        }
        if (frame_.scene && frame_.scene->path_trace) {
            forget(compositor_histories_, frame_.target);
            const detail::HdrImage world =
                path_trace(*frame_.scene, frame_.target, target.width, target.height);
            forward_post(frame_.scene->post, world, target);
            record_frame_graph(*frame_.scene, target.width, target.height, target.width,
                               target.height, false, false, false, false, false);
        } else if (frame_.scene && frame_.scene->method == RenderMethod::ForwardPlus) {
            const Scene3D& scene = *frame_.scene;
            const bool fsr2 = detail::uses_fsr2(scene);
            const std::array<std::uint32_t, 2> size =
                fsr2 ? detail::fsr2_render_size(scene, target.width, target.height)
                     : std::array{target.width, target.height};
            const bool has_meshes = !mesh_draws_.empty() || !cluster_jobs_.empty();
            const bool ssr_was_primed =
                has_meshes && detail::uses_ssr(scene) &&
                std::ranges::any_of(ssr_histories_, [&](const auto& pair) {
                    return pair.first == frame_.target && pair.second.primed;
                });
            if (detail::uses_effects(scene)) {
                prepare_effects(scene, frame_.target, size[0], size[1], target.width,
                                target.height);
            } else {
                forget(compositor_histories_, frame_.target);
            }
            detail::HdrImage world = cleared_world(size[0], size[1]);
            std::vector<float> depth;
            std::vector<float> velocity;
            blur_motion_.clear();
            Fsr2State* fsr2_state = nullptr;
            Fsr2Camera fsr2_camera;
            bool fsr2_first_frame = false;
            if (fsr2) {
                auto state = this->fsr2_state(
                    frame_.target, {size[0], size[1], target.width, target.height},
                    detail::uses_fsr3(scene), scene.fsr2 ? scene.fsr2->upscaler : std::string{});
                if (!state) {
                    return state.error();
                }
                fsr2_state = state.value();
                const std::uint32_t phases = detail::fsr2_phase_count(size[0], target.width);
                fsr2_state->clock.advance(phases);
                fsr2_first_frame = fsr2_state->clock.frames == 0;
                fsr2_camera = Fsr2Camera{.jitter = detail::camera_jitter(fsr2_state->clock.frames,
                                                                         phases, size[0], size[1]),
                                         .previous = fsr2_state->clock.frames == 0
                                                         ? multiply(scene.projection, scene.camera)
                                                         : fsr2_state->view_projection,
                                         .velocity = &velocity};
            }
            const bool taa_was_primed =
                has_meshes && detail::uses_taa(scene) &&
                std::ranges::any_of(taa_histories_, [&](const auto& pair) {
                    return pair.first == frame_.target && pair.second.primed;
                });
            std::array<float, 2> sky_jitter = fsr2_camera.jitter;
            if (detail::uses_taa(scene) && (!mesh_draws_.empty() || !cluster_jobs_.empty())) {
                sky_jitter = detail::taa_jitter(taa_history(frame_.target, size[0], size[1]).frames,
                                                size[0], size[1]);
            }
            if (!mesh_draws_.empty() || !cluster_jobs_.empty() || !scene.splats.clouds.empty()) {
                depth = draw_meshes(scene, {.bytes = nullptr, .hdr = &world},
                                    fsr2_state != nullptr ? &fsr2_camera : nullptr, &sky_jitter);
            } else {
                forget(hzb_histories_, frame_.target);
                if (detail::uses_taa(scene)) {
                    for (auto& [id, history] : taa_histories_) {
                        if (id == frame_.target) {
                            history.primed = false;
                        }
                    }
                }
                std::vector<float> cleared(std::size_t{size[0]} * size[1], 0.0F);
                run_effects(scene, {.bytes = nullptr, .hdr = &world}, EffectCallback::PreOpaque,
                            cleared, {});
                run_effects(scene, {.bytes = nullptr, .hdr = &world}, EffectCallback::PostOpaque,
                            cleared, {});
                draw_sky(scene, {.bytes = nullptr, .hdr = &world}, sky_jitter);
                for (const EffectCallback point :
                     {EffectCallback::PostSky, EffectCallback::PreTransparent,
                      EffectCallback::PostTransparent}) {
                    run_effects(scene, {.bytes = nullptr, .hdr = &world}, point, cleared, {});
                }
            }
            depth.resize(std::size_t{size[0]} * size[1], 0.0F);
            if (fsr2_state != nullptr) {
                velocity.resize(std::size_t{size[0]} * size[1] * 2, detail::kInvalidMotion);
                world = upscale_fsr2(scene, *fsr2_state, fsr2_camera, world, depth, velocity,
                                     target.width, target.height);
            }
            run_effects(scene, {.bytes = nullptr, .hdr = &world}, EffectCallback::PostUpscale, {},
                        {});
            if (detail::uses_dof(scene.post)) {
                world =
                    depth_of_field(scene, world, depth,
                                   fsr2 ? detail::PostSize{size[0], size[1]} : detail::PostSize{});
            }
            if (detail::uses_motion_blur(scene)) {
                world = motion_blur(scene, world, depth,
                                    fsr2 ? detail::PostSize{size[0], size[1]} : detail::PostSize{});
            }
            forward_post(scene.post, world, target);
            run_tonemap_effects(scene, target);
            record_frame_graph(scene, size[0], size[1], target.width, target.height, has_meshes,
                               taa_was_primed, ssr_was_primed, fsr2_first_frame,
                               !blur_motion_.empty());
        } else if (frame_.scene && detail::uses_effects(*frame_.scene)) {
            const Scene3D& scene = *frame_.scene;
            const bool has_meshes = !mesh_draws_.empty() || !cluster_jobs_.empty();
            prepare_effects(scene, frame_.target, target.width, target.height, target.width,
                            target.height);
            Image world = target;
            const std::array<float, 2> sky_jitter{};
            if (has_meshes) {
                (void)draw_meshes(scene, {.bytes = &world, .hdr = nullptr}, nullptr, &sky_jitter);
            } else {
                forget(hzb_histories_, frame_.target);
                std::vector<float> cleared(std::size_t{target.width} * target.height, 0.0F);
                run_effects(scene, {.bytes = &world, .hdr = nullptr}, EffectCallback::PreOpaque,
                            cleared, {});
                run_effects(scene, {.bytes = &world, .hdr = nullptr}, EffectCallback::PostOpaque,
                            cleared, {});
                draw_sky(scene, {.bytes = &world, .hdr = nullptr}, sky_jitter);
                for (const EffectCallback point :
                     {EffectCallback::PostSky, EffectCallback::PreTransparent,
                      EffectCallback::PostTransparent}) {
                    run_effects(scene, {.bytes = &world, .hdr = nullptr}, point, cleared, {});
                }
            }
            run_effects(scene, {.bytes = &world, .hdr = nullptr}, EffectCallback::PostUpscale, {},
                        {});
            if (detail::post_processes(scene.post)) {
                post_process(scene.post, world, target);
            } else {
                target = std::move(world);
            }
            run_tonemap_effects(scene, target);
            record_frame_graph(scene, target.width, target.height, target.width, target.height,
                               has_meshes, false, false, false, false);
        } else if (frame_.scene && detail::post_processes(frame_.scene->post)) {
            forget(compositor_histories_, frame_.target);
            const bool has_meshes = !mesh_draws_.empty() || !cluster_jobs_.empty();
            Image world = target;
            draw_sky(*frame_.scene, {.bytes = &world, .hdr = nullptr});
            if (has_meshes) {
                draw_meshes(*frame_.scene, {.bytes = &world, .hdr = nullptr});
            } else {
                forget(hzb_histories_, frame_.target);
            }
            post_process(frame_.scene->post, world, target);
            record_frame_graph(*frame_.scene, target.width, target.height, target.width,
                               target.height, has_meshes, false, false, false, false);
        } else if (frame_.scene) {
            forget(compositor_histories_, frame_.target);
            draw_sky(*frame_.scene, {.bytes = &target, .hdr = nullptr});
            if (!mesh_draws_.empty() || !cluster_jobs_.empty()) {
                draw_meshes(*frame_.scene, {.bytes = &target, .hdr = nullptr});
            } else {
                forget(hzb_histories_, frame_.target);
            }
        } else {
            forget(compositor_histories_, frame_.target);
        }
        const Mat4 view = frame_.view.value_or(
            pixel_projection(static_cast<float>(target.width), static_cast<float>(target.height)));
        for (const Batch& batch : batches_) {
            draw_batch(batch,
                       batch.material.transform ? multiply(view, *batch.material.transform) : view,
                       target);
        }
        count_frame(target);
        if (frame_.scene && detail::uses_motion_vectors(*frame_.scene)) {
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

    SoftwareShader* find_shader(ShaderId shader) {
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

    void post_process(const PostProcess& post, const Image& world, Image& target) {
        const Image none;
        const Image* lut = &none;
        if (post.adjustments && post.color_correction != TextureId::None) {
            lut = &find(post.color_correction)->image();
        }
        std::array<Image, detail::kGlowLevels> levels;
        if (post.glow) {
            const auto sizes = detail::glow_sizes(target.width, target.height);
            for (std::size_t i = 0; i < levels.size(); ++i) {
                levels.at(i).width = sizes.at(i).width;
                levels.at(i).height = sizes.at(i).height;
            }
            const auto pass = [&](detail::PostPass kind, const Image& from, Image& to) {
                detail::run_post_pass(detail::post_uniforms(post, kind, to.width, to.height), from,
                                      none, none, to);
            };
            pass(detail::PostPass::GlowFilter, world, levels[0]);
            for (std::size_t i = 1; i < levels.size(); ++i) {
                pass(detail::PostPass::GlowDownsample, levels.at(i - 1), levels.at(i));
            }
            for (std::size_t i = levels.size() - 1; i-- > 0;) {
                pass(detail::PostPass::GlowUpsample, levels.at(i + 1), levels.at(i));
            }
        }
        detail::run_post_pass(detail::post_uniforms(post, detail::PostPass::Post, target.width,
                                                    target.height, lut->width, lut->height),
                              world, post.glow ? levels[0] : none, *lut, target);
    }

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

    detail::HdrImage motion_blur(const Scene3D& scene, const detail::HdrImage& world,
                                 std::span<const float> depth, detail::PostSize depth_size) {
        MotionBlurState& state = motion_blur_state(frame_.target);
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        const Mat4 previous = state.primed ? state.view_projection : view_projection;
        state = {.view_projection = view_projection, .primed = true};
        detail::HdrImage out;
        detail::run_motion_blur_pass(
            detail::motion_blur_uniforms(scene.post, world.width, world.height,
                                         detail::reprojection(view_projection, previous),
                                         depth_size, blur_motion_.empty()),
            world, depth, blur_motion_, out);
        return out;
    }

    void forward_post(const PostProcess& post, const detail::HdrImage& world, Image& target) {
        const float luminance = post.auto_exposure ? measure_brightness(post, world) : 1.0F;
        const Image none;
        const Image* lut = &none;
        if (post.adjustments && post.color_correction != TextureId::None) {
            lut = &find(post.color_correction)->image();
        }
        std::vector<detail::HdrImage> levels;
        if (post.glow) {
            const detail::GlowPlan plan =
                detail::forward_glow_plan(post, target.width, target.height);
            levels.resize(plan.count);
            detail::HdrImage horizontal;
            for (std::size_t i = 0; i < levels.size(); ++i) {
                const detail::PostSize size = plan.sizes.at(i);
                const detail::ForwardPass kind =
                    i == 0 ? detail::ForwardPass::GlowFirst : detail::ForwardPass::GlowNext;
                detail::run_forward_glow_pass(
                    detail::forward_post_uniforms(post, kind, size.width, size.height, target.width,
                                                  target.height, 0, 0, true),
                    i == 0 ? world : levels.at(i - 1), horizontal, luminance);
                detail::run_forward_glow_pass(
                    detail::forward_post_uniforms(post, kind, size.width, size.height, target.width,
                                                  target.height, 0, 0, false),
                    horizontal, levels.at(i), luminance);
            }
        }
        detail::run_forward_tonemap_pass(
            detail::forward_post_uniforms(post, detail::ForwardPass::Tonemap, target.width,
                                          target.height, target.width, target.height, lut->width,
                                          lut->height),
            world, levels, *lut, target, luminance);
    }

    float measure_brightness(const PostProcess& post, const detail::HdrImage& world) {
        const bool set = !brightness_ || brightness_->width != world.width ||
                         brightness_->height != world.height ||
                         brightness_->version != post.auto_exposure_version;
        const float previous = brightness_ ? brightness_->value : 0.0F;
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
        brightness_ = Brightness{.width = world.width,
                                 .height = world.height,
                                 .version = post.auto_exposure_version,
                                 .value = level.values.at(0)};
        return brightness_->value;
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

    void draw_capture(const Scene3D& scene, const ProbeCapture& capture) {
        Texture& atlas = textures_.at(capture.atlas);
        const std::uint32_t size = atlas.desc.width;
        detail::HdrImage world = cleared_world(size, size);
        draw_sky(scene, {.bytes = nullptr, .hdr = &world});
        if (!mesh_draws_.empty() || !cluster_jobs_.empty() || !scene.splats.clouds.empty()) {
            draw_meshes(scene, {.bytes = nullptr, .hdr = &world});
        }
        if (capture_raw_.size != size) {
            capture_raw_ = empty_cube(size);
        }
        const std::size_t face = std::size_t{capture.face} * size * size;
        for (std::size_t i = 0; i < std::size_t{size} * size; ++i) {
            capture_raw_.levels[0][face + i] = {detail::round_half(world.pixels[i * 4]),
                                                detail::round_half(world.pixels[(i * 4) + 1]),
                                                detail::round_half(world.pixels[(i * 4) + 2]),
                                                1.0F};
        }
        if (capture.face + 1 == detail::kCubeFaces) {
            detail::cube_mipmaps(capture_raw_, true);
            atlas.cubes.at(capture.cube) =
                detail::filter_cube(capture_raw_, true, capture.ggx_samples);
        }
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

    struct EffectsFrame {
        detail::FrameGraph graph;
        detail::CompiledGraph compiled;
        std::vector<EffectCallback> pass_callbacks;
        std::vector<std::array<std::uint32_t, 2>> texture_sizes;
        std::vector<std::vector<std::array<float, 4>>> transient_slots;
        std::vector<bool> transient_written;
        std::vector<std::int32_t> texture_slots;
        std::vector<CompositorHistoryEntry*> history_entries;
        const Scene3D* active_scene = nullptr;
        const WorldTarget* active_hdr = nullptr;
        Image* active_ldr = nullptr;
        std::uint32_t active_width = 0;
        std::uint32_t active_height = 0;
        std::span<const float> active_depth;
        std::span<float> active_depth_mut;
        std::span<const std::array<float, 4>> active_normals;
        bool active_has_depth = false;
        const detail::MeshCameraUniforms* active_camera = nullptr;
        const detail::MeshSceneUniforms* active_lights = nullptr;
        const detail::MeshMaps* active_maps = nullptr;
        std::vector<ClipVertex>* active_corners = nullptr;
    };

    CompositorHistoryEntry& compositor_history_entry(CompositorHistory& history,
                                                     const CompositorTextureDesc& desc,
                                                     std::uint32_t width, std::uint32_t height) {
        auto it = history.entries.find(desc.name);
        if (it == history.entries.end()) {
            it = history.entries.try_emplace(desc.name).first;
        }
        CompositorHistoryEntry* found = &it->second;
        if (found->width != width || found->height != height || found->format != desc.format) {
            const std::size_t pixels = std::size_t{width} * height;
            const std::array<float, 4> clear =
                detail::quantize_compositor_texel({0.0F, 0.0F, 0.0F, 0.0F}, desc.format);
            found->buffers[0].assign(pixels, clear);
            found->buffers[1].assign(pixels, clear);
            found->width = width;
            found->height = height;
            found->format = desc.format;
            found->front = 0;
        }
        return *found;
    }

    void prepare_effects(const Scene3D& scene, TextureId target_id, std::uint32_t scene_w,
                         std::uint32_t scene_h, std::uint32_t output_w, std::uint32_t output_h) {
        auto frame = std::make_unique<EffectsFrame>();
        const std::size_t tex_count = scene.effect_textures.size();
        frame->texture_sizes.resize(tex_count);
        frame->texture_slots.assign(tex_count, -1);
        frame->history_entries.assign(tex_count, nullptr);
        std::vector<detail::GraphResource> tex_resources(tex_count);
        const detail::GraphResource screen_res = frame->graph.import("screen");

        bool any_history = false;
        for (const CompositorTextureDesc& desc : scene.effect_textures) {
            if (desc.history) {
                any_history = true;
                break;
            }
        }
        CompositorHistory* history = nullptr;
        if (any_history) {
            history = &state_for(compositor_histories_, target_id);
            std::erase_if(history->entries, [&](const auto& pair) {
                return std::ranges::none_of(scene.effect_textures,
                                            [&](const CompositorTextureDesc& desc) {
                                                return desc.history && desc.name == pair.first;
                                            });
            });
        } else {
            forget(compositor_histories_, target_id);
        }

        for (std::size_t i = 0; i < tex_count; ++i) {
            const CompositorTextureDesc& desc = scene.effect_textures[i];
            const std::array<std::uint32_t, 2> size =
                detail::compositor_texture_size(desc, scene_w, scene_h, output_w, output_h);
            frame->texture_sizes[i] = size;
            if (desc.history) {
                tex_resources[i] = frame->graph.import(desc.name);
                frame->history_entries[i] =
                    &compositor_history_entry(*history, desc, size[0], size[1]);
            } else {
                const std::uint64_t bytes =
                    std::uint64_t{size[0]} * size[1] * detail::compositor_format_bytes(desc.format);
                const std::uint64_t key = (std::uint64_t{size[0]} << 32U) |
                                          (std::uint64_t{size[1]} << 8U) |
                                          static_cast<std::uint64_t>(desc.format);
                tex_resources[i] = frame->graph.transient(desc.name, {.key = key, .bytes = bytes});
            }
        }

        std::vector<bool> planned_written(tex_count, false);
        for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
            if (step.kind == detail::EffectStep::Kind::MeshPass) {
                const std::size_t idx = step.index;
                const MeshPass3D& mesh_pass = scene.mesh_passes[idx];
                detail::GraphPassDesc pass;
                pass.name = "mesh_pass_" + std::to_string(idx);
                pass.kind = detail::GraphPassKind::Cpu;
                pass.side_effects = mesh_pass.depth_write;
                if (mesh_pass.output == kCompositorOutputScreen) {
                    if (!mesh_pass.clear_output) {
                        pass.reads.push_back(screen_res);
                    }
                    pass.writes.push_back(screen_res);
                } else {
                    const auto tex_idx = static_cast<std::size_t>(mesh_pass.output);
                    const CompositorTextureDesc& desc = scene.effect_textures.at(tex_idx);
                    const detail::GraphResource res = tex_resources.at(tex_idx);
                    if (!mesh_pass.clear_output && (desc.history || planned_written[tex_idx])) {
                        pass.reads.push_back(res);
                    }
                    pass.writes.push_back(res);
                    planned_written[tex_idx] = true;
                }
                const std::uint32_t pass_id = frame->graph.add_pass(
                    std::move(pass),
                    [this, idx](const detail::GraphContext&) { run_mesh_pass(idx); });
                if (frame->pass_callbacks.size() <= pass_id) {
                    frame->pass_callbacks.resize(static_cast<std::size_t>(pass_id) + 1);
                }
                frame->pass_callbacks[pass_id] = step.callback;
                continue;
            }
            const std::size_t idx = step.index;
            const CompositorEffect3D& effect = scene.effects[idx];
            detail::GraphPassDesc pass;
            pass.name = "compositor_" + std::to_string(idx);
            pass.kind = detail::GraphPassKind::Cpu;
            pass.reads.push_back(screen_res);
            for (const std::int32_t named : effect.named_textures) {
                if (named >= 0) {
                    const detail::GraphResource res =
                        tex_resources.at(static_cast<std::size_t>(named));
                    if (std::ranges::find(pass.reads, res) == pass.reads.end()) {
                        pass.reads.push_back(res);
                    }
                }
            }
            for (std::uint32_t o = 0; o < effect.output_count; ++o) {
                const std::int32_t target = effect.outputs.at(o);
                const detail::GraphResource res =
                    target == kCompositorOutputScreen
                        ? screen_res
                        : tex_resources.at(static_cast<std::size_t>(target));
                if (std::ranges::find(pass.writes, res) == pass.writes.end()) {
                    pass.writes.push_back(res);
                }
                if (target >= 0) {
                    planned_written[static_cast<std::size_t>(target)] = true;
                }
            }
            const std::uint32_t pass_id =
                frame->graph.add_pass(std::move(pass), [this, idx](const detail::GraphContext&) {
                    run_effect_pass(idx);
                });
            if (frame->pass_callbacks.size() <= pass_id) {
                frame->pass_callbacks.resize(static_cast<std::size_t>(pass_id) + 1);
            }
            frame->pass_callbacks[pass_id] = step.callback;
        }

        auto compiled = frame->graph.compile();
        if (!compiled) {
            return;
        }
        frame->compiled = std::move(compiled).value();
        frame->transient_slots.resize(frame->compiled.allocations.size());
        frame->transient_written.assign(tex_count, false);
        for (std::size_t s = 0; s < frame->compiled.allocations.size(); ++s) {
            const std::uint64_t key = frame->compiled.allocations[s].key;
            const auto w = static_cast<std::uint32_t>(key >> 32U);
            const auto h = static_cast<std::uint32_t>((key >> 8U) & 0xFFFFFFU);
            frame->transient_slots[s].assign(std::size_t{w} * h, {0.0F, 0.0F, 0.0F, 0.0F});
        }
        for (std::size_t i = 0; i < tex_count; ++i) {
            if (!scene.effect_textures[i].history) {
                const std::uint32_t slot = frame->compiled.slots[tex_resources[i]];
                if (slot < frame->transient_slots.size()) {
                    frame->texture_slots[i] = static_cast<std::int32_t>(slot);
                }
            }
        }
        effects_frame_ = std::move(frame);
    }

    static detail::GraphShape sw_color_shape(std::uint8_t format, detail::PostSize size,
                                             std::uint64_t texel_bytes, bool storage = false) {
        return {.key = (static_cast<std::uint64_t>(storage ? 1U : 0U) << 56U) |
                       (static_cast<std::uint64_t>(format) << 48U) |
                       (static_cast<std::uint64_t>(size.width) << 24U) | size.height,
                .bytes = std::uint64_t{size.width} * size.height * texel_bytes};
    }

    static detail::GraphShape sw_depth_shape(detail::PostSize size) {
        return {.key = (std::uint64_t{1U} << 57U) | (std::uint64_t{200U} << 48U) |
                       (static_cast<std::uint64_t>(size.width) << 24U) | size.height,
                .bytes = std::uint64_t{size.width} * size.height * 4U};
    }

    static std::pair<std::uint8_t, std::uint64_t> sw_ssao_format(std::uint32_t texture) {
        if (texture == detail::kSsaoFinal) {
            return {1, 8};
        }
        switch (detail::ssao_format(texture)) {
        case detail::SsaoFormat::R16F:
            return {10, 2};
        case detail::SsaoFormat::RG8:
            return {11, 2};
        case detail::SsaoFormat::R8:
            return {12, 1};
        case detail::SsaoFormat::R32F:
            return {13, 4};
        }
        return {13, 4};
    }

    static std::pair<std::uint8_t, std::uint64_t> sw_ssr_format(std::uint32_t texture) {
        switch (detail::ssr_format(texture)) {
        case detail::SsrFormat::R32F:
            return {13, 4};
        case detail::SsrFormat::RGBA8:
            return {2, 4};
        case detail::SsrFormat::RGBA16F:
            return {1, 8};
        case detail::SsrFormat::RGBA32F:
            return {14, 16};
        case detail::SsrFormat::R8:
            return {12, 1};
        }
        return {2, 4};
    }

    static std::uint8_t sw_compositor_format(CompositorTextureFormat format) {
        switch (format) {
        case CompositorTextureFormat::Rgba16f:
            return 1;
        case CompositorTextureFormat::Rgba8:
            return 2;
        case CompositorTextureFormat::R16f:
            return 10;
        case CompositorTextureFormat::R8:
            return 12;
        case CompositorTextureFormat::Rg16f:
            return 15;
        }
        return 1;
    }

    bool is_compositor_compute(ShaderId shader) const {
        const auto it = shaders_.find(shader);
        return it != shaders_.end() && it->second->compositor_compute;
    }

    void record_frame_graph(const Scene3D& scene, std::uint32_t scene_w, std::uint32_t scene_h,
                            std::uint32_t display_w, std::uint32_t display_h, bool has_meshes,
                            bool taa_primed, bool ssr_primed, bool fsr_first_frame,
                            bool has_blur_motion) {
        using detail::GraphPassKind;
        using detail::GraphResource;
        constexpr GraphResource kNoRes = std::numeric_limits<GraphResource>::max();
        constexpr std::uint8_t kFmtHdr = 1;
        constexpr std::uint8_t kFmtRgba8 = 2;
        constexpr std::uint8_t kFmtLuma = 13;
        constexpr std::uint8_t kFmtNormal = 2;
        constexpr std::uint8_t kFmtVel = 15;
        constexpr std::uint8_t kFmtRg8 = 11;
        constexpr std::uint8_t kFmtR16f = 10;
        constexpr std::uint8_t kFmtR8 = 12;
        const detail::PostSize render_size{.width = scene_w, .height = scene_h};
        const detail::PostSize display_size{.width = display_w, .height = display_h};
        const bool forward = scene.method == RenderMethod::ForwardPlus;
        const bool path_traced = scene.path_trace.has_value();
        const bool compat_effects = !forward && detail::uses_effects(scene);
        const bool post = !forward && detail::post_processes(scene.post);
        const bool fsr2 = forward && detail::uses_fsr2(scene);
        const bool fsr3 = fsr2 && detail::uses_fsr3(scene);
        const bool effects = detail::uses_effects(scene) && !path_traced;
        const bool post_tonemap =
            effects && !detail::effects_at(scene, EffectCallback::PostTonemap).empty();
        const bool world = has_meshes || detail::sky_draws(scene) ||
                           (forward && (detail::uses_dof(scene.post) || fsr2 ||
                                        detail::uses_motion_blur(scene) || effects)) ||
                           compat_effects || path_traced;
        if (!world && !forward && !compat_effects && !post) {
            return;
        }

        detail::FrameGraph graph;
        const GraphResource frame_res = graph.import("frame");
        const GraphResource screen_res = graph.import("screen");
        const GraphResource forward_world_res =
            forward
                ? graph.transient("forward_world", sw_color_shape(kFmtHdr, display_size, 8, true))
                : kNoRes;
        const GraphResource fsr_color_res =
            fsr2 ? graph.transient("fsr_color", sw_color_shape(kFmtHdr, render_size, 8, true))
                 : kNoRes;
        const GraphResource post_world_res =
            (!forward && (post || compat_effects))
                ? graph.transient("post_world", sw_color_shape(kFmtRgba8, display_size, 4))
                : kNoRes;
        const GraphResource ldr_res =
            post_tonemap ? graph.transient("ldr", sw_color_shape(kFmtRgba8, display_size, 4))
                         : kNoRes;
        const GraphResource depth_res =
            world ? graph.transient("scene_depth", sw_depth_shape(render_size)) : kNoRes;
        const GraphResource scene_world_res =
            forward ? (fsr2 ? fsr_color_res : forward_world_res)
                    : ((post || compat_effects) ? post_world_res : frame_res);
        const GraphResource upscale_world_res =
            forward ? forward_world_res : ((post || compat_effects) ? post_world_res : frame_res);

        std::vector<GraphResource> effect_tex(scene.effect_textures.size(), kNoRes);
        std::vector<bool> effect_written(scene.effect_textures.size(), false);
        std::vector<bool> effect_storage(scene.effect_textures.size(), false);
        if (effects) {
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
                            effect_storage[idx] = true;
                        }
                    }
                }
            }
            for (std::size_t i = 0; i < scene.effect_textures.size(); ++i) {
                const CompositorTextureDesc& desc = scene.effect_textures[i];
                const std::array<std::uint32_t, 2> sz =
                    detail::compositor_texture_size(desc, scene_w, scene_h, display_w, display_h);
                if (desc.history) {
                    effect_tex[i] = graph.import(desc.name);
                } else {
                    effect_tex[i] = graph.transient(
                        desc.name, sw_color_shape(sw_compositor_format(desc.format), {sz[0], sz[1]},
                                                  detail::compositor_format_bytes(desc.format),
                                                  effect_storage[i]));
                }
            }
        }
        const auto add_fx_point = [&](EffectCallback point, GraphResource scr, GraphResource dep,
                                      GraphResource norm, bool has_norm) {
            if (!effects) {
                return;
            }
            const bool has_depth = detail::effect_point_has_depth(point);
            const std::uint32_t sw =
                point == EffectCallback::PostUpscale || point == EffectCallback::PostTonemap
                    ? display_w
                    : scene_w;
            const std::uint32_t sh =
                point == EffectCallback::PostUpscale || point == EffectCallback::PostTonemap
                    ? display_h
                    : scene_h;
            const std::uint8_t sfmt =
                point == EffectCallback::PostTonemap ? kFmtRgba8 : (forward ? kFmtHdr : kFmtRgba8);
            const std::uint64_t sbytes = sfmt == kFmtHdr ? 8 : 4;
            for (const detail::EffectStep& step : detail::ordered_effect_steps(scene)) {
                if (step.callback != point) {
                    continue;
                }
                if (step.kind == detail::EffectStep::Kind::MeshPass) {
                    const MeshPass3D& mp = scene.mesh_passes[step.index];
                    detail::GraphPassDesc pass;
                    pass.name = "mesh_pass_" + std::to_string(step.index);
                    pass.kind = GraphPassKind::Render;
                    pass.side_effects = mp.depth_write;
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
                        const auto idx = static_cast<std::size_t>(mp.output);
                        const CompositorTextureDesc& desc = scene.effect_textures.at(idx);
                        if (!desc.history && !mp.clear_output && effect_written[idx]) {
                            pass.reads.push_back(effect_tex[idx]);
                        }
                        pass.writes.push_back(effect_tex[idx]);
                        effect_written[idx] = true;
                    }
                    graph.add_pass(std::move(pass));
                    continue;
                }
                const CompositorEffect3D& fx = scene.effects[step.index];
                const bool compute = is_compositor_compute(fx.shader);
                bool writes_screen = false;
                for (std::uint32_t o = 0; o < fx.output_count; ++o) {
                    if (fx.outputs.at(o) == kCompositorOutputScreen) {
                        writes_screen = true;
                        break;
                    }
                }
                detail::GraphPassDesc pass;
                pass.name = "compositor_" + std::to_string(step.index);
                pass.kind = compute ? GraphPassKind::Compute : GraphPassKind::Render;
                if (has_depth && dep != kNoRes) {
                    pass.reads.push_back(dep);
                }
                if (has_depth && has_norm && norm != kNoRes && fx.normal_roughness) {
                    pass.reads.push_back(norm);
                }
                if (writes_screen) {
                    const GraphResource copy_res =
                        graph.transient("effect screen", sw_color_shape(sfmt, {sw, sh}, sbytes));
                    graph.add_pass({.name = "effect copy",
                                    .kind = GraphPassKind::Copy,
                                    .reads = {scr},
                                    .writes = {copy_res}});
                    pass.reads.push_back(copy_res);
                } else {
                    pass.reads.push_back(scr);
                }
                for (const std::int32_t named : fx.named_textures) {
                    if (named >= 0) {
                        const GraphResource res = effect_tex.at(static_cast<std::size_t>(named));
                        if (std::ranges::find(pass.reads, res) == pass.reads.end()) {
                            pass.reads.push_back(res);
                        }
                    }
                }
                std::vector<std::pair<GraphResource, GraphResource>> staged;
                for (std::uint32_t o = 0; o < fx.output_count; ++o) {
                    const std::int32_t out = fx.outputs.at(o);
                    const GraphResource dst = out == kCompositorOutputScreen
                                                  ? scr
                                                  : effect_tex.at(static_cast<std::size_t>(out));
                    const bool has_storage =
                        out == kCompositorOutputScreen
                            ? (point != EffectCallback::PostTonemap && sfmt == kFmtHdr)
                            : (scene.effect_textures.at(static_cast<std::size_t>(out)).format ==
                               CompositorTextureFormat::Rgba16f);
                    if (compute && !has_storage) {
                        const std::uint32_t tw =
                            out == kCompositorOutputScreen
                                ? sw
                                : detail::compositor_texture_size(
                                      scene.effect_textures.at(static_cast<std::size_t>(out)),
                                      scene_w, scene_h, display_w, display_h)[0];
                        const std::uint32_t th =
                            out == kCompositorOutputScreen
                                ? sh
                                : detail::compositor_texture_size(
                                      scene.effect_textures.at(static_cast<std::size_t>(out)),
                                      scene_w, scene_h, display_w, display_h)[1];
                        const GraphResource stage_res = graph.transient(
                            "compositor stage", sw_color_shape(kFmtHdr, {tw, th}, 8, true));
                        pass.writes.push_back(stage_res);
                        staged.emplace_back(stage_res, dst);
                    } else if (std::ranges::find(pass.writes, dst) == pass.writes.end()) {
                        pass.writes.push_back(dst);
                    }
                    if (out >= 0) {
                        effect_written[static_cast<std::size_t>(out)] = true;
                    }
                }
                graph.add_pass(std::move(pass));
                for (const auto& [stage_res, dst] : staged) {
                    graph.add_pass({.name = "compositor stage copy",
                                    .kind = GraphPassKind::Render,
                                    .reads = {stage_res},
                                    .writes = {dst}});
                }
            }
        };

        GraphResource motion_res = kNoRes;
        if (path_traced) {
            const GraphResource pd = graph.transient("prepass_depth", sw_depth_shape(render_size));
            const GraphResource pn =
                graph.transient("prepass_normals", sw_color_shape(kFmtNormal, render_size, 4));
            graph.add_pass(
                {.name = "path_prepass_clear", .kind = GraphPassKind::Render, .writes = {pd, pn}});
            graph.add_pass({.name = "path_trace",
                            .kind = GraphPassKind::Compute,
                            .reads = {pd, pn},
                            .writes = {scene_world_res, depth_res}});
        } else if (world) {
            const bool ssao = has_meshes && forward && detail::uses_ssao(scene);
            const bool ssr = has_meshes && forward && detail::uses_ssr(scene);
            const bool taa = has_meshes && forward && detail::uses_taa(scene);
            const bool blur = has_meshes && forward && detail::uses_motion_blur(scene);
            const bool motion = has_meshes && (taa || fsr2 || blur);
            const bool effect_normals = has_meshes && detail::effects_need_normals(scene);
            const bool has_prepass = ssao || ssr || motion || effect_normals;
            const bool has_subsurface_draw = std::ranges::any_of(mesh_draws_, [](const auto& d) {
                return d.shadows != ShadowCasting::ShadowsOnly &&
                       detail::draws_subsurface(d.material);
            });
            const bool has_blend_draw = std::ranges::any_of(mesh_draws_, [](const auto& d) {
                return d.shadows != ShadowCasting::ShadowsOnly &&
                       detail::draws_mesh_blend(d.material);
            });
            const bool subsurface =
                has_meshes && forward && detail::uses_subsurface(scene) && has_subsurface_draw;
            const bool blending =
                has_meshes && forward && detail::uses_mesh_blend(scene) && has_blend_draw;
            const bool forward_sky = (forward || effects) && detail::sky_draws(scene);
            GraphResource prepass_depth_res = kNoRes;
            GraphResource prepass_normals_res = kNoRes;
            GraphResource fsr_vel_res = kNoRes;
            if (fsr2) {
                fsr_vel_res =
                    graph.transient("fsr_velocity", sw_color_shape(kFmtVel, render_size, 4));
            }
            if (has_prepass) {
                prepass_normals_res =
                    graph.transient("prepass_normals", sw_color_shape(kFmtNormal, render_size, 4));
                prepass_depth_res = graph.transient("prepass_depth", sw_depth_shape(render_size));
                std::vector<GraphResource> writes{prepass_normals_res, prepass_depth_res};
                if (motion) {
                    motion_res = fsr2 && !taa ? fsr_vel_res : graph.import("motion_velocity");
                    writes.push_back(motion_res);
                }
                graph.add_pass({.name = "prepass",
                                .kind = GraphPassKind::Render,
                                .writes = std::move(writes)});
                if (ssao) {
                    const detail::SsaoPlan plan =
                        detail::ssao_plan(scene.ssao.settings, scene_w, scene_h);
                    std::array<GraphResource, detail::kSsaoTextures> made{};
                    made.fill(kNoRes);
                    for (std::uint32_t i = 0; i < detail::kSsaoTextures; ++i) {
                        const detail::PostSize sz = plan.sizes.at(i);
                        if (sz.width != 0 && i != detail::kSsaoFinal) {
                            const auto [fmt, bytes] = sw_ssao_format(i);
                            made.at(i) = graph.transient("ssao " + std::to_string(i),
                                                         sw_color_shape(fmt, sz, bytes));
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
                        graph.add_pass({.name = "ssao",
                                        .kind = GraphPassKind::Render,
                                        .reads = std::move(reads),
                                        .writes = {made.at(step.target)}});
                    }
                }
            } else if (fsr2) {
                graph.add_pass({.name = "fsr_clear_velocity",
                                .kind = GraphPassKind::Render,
                                .writes = {fsr_vel_res}});
            }
            const auto add_ssr_block = [&](GraphResource hist_res) {
                const detail::SsrPlan plan = detail::ssr_plan(scene.ssr.settings, scene_w, scene_h);
                std::array<GraphResource, detail::kSsrTextures> made{};
                made.fill(kNoRes);
                for (std::uint32_t i = 0; i < detail::kSsrTextures; ++i) {
                    const detail::PostSize sz = plan.sizes.at(i);
                    if (sz.width != 0 && i != detail::kSsrFinal) {
                        const auto [fmt, bytes] = sw_ssr_format(i);
                        made.at(i) = graph.transient("ssr " + std::to_string(i),
                                                     sw_color_shape(fmt, sz, bytes));
                    }
                }
                made.at(detail::kSsrFinal) = screen_res;
                const GraphResource hiz_mips = graph.import("ssr hiz mips");
                const GraphResource color_mips = graph.import("ssr color mips");
                std::array<bool, detail::kSsrTextures> written{};
                for (const detail::SsrStep& step : plan.steps) {
                    if (step.pass == detail::SsrPass::CopyLevels) {
                        const bool hiz = step.target == detail::kSsrHizMips;
                        std::vector<GraphResource> reads;
                        for (std::uint32_t l = 0; l < plan.levels; ++l) {
                            reads.push_back(
                                made.at((hiz ? detail::kSsrHiz : detail::kSsrColor) + l));
                        }
                        graph.add_pass({.name = hiz ? "ssr copy hiz" : "ssr copy color",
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
                            r = hist_res;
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
                    graph.add_pass({.name = "ssr",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = std::move(writes)});
                }
            };
            const auto add_color_block = [&](bool with_fx) {
                const bool fx_on = with_fx && effects;
                const bool has_norm =
                    has_prepass && has_meshes && detail::effects_need_normals(scene);
                if (!has_meshes) {
                    graph.add_pass({.name = "color_clear",
                                    .kind = GraphPassKind::Render,
                                    .writes = {scene_world_res, depth_res}});
                    if (fx_on) {
                        add_fx_point(EffectCallback::PreOpaque, scene_world_res, depth_res,
                                     prepass_normals_res, has_norm);
                        add_fx_point(EffectCallback::PostOpaque, scene_world_res, depth_res,
                                     prepass_normals_res, has_norm);
                        if (forward_sky) {
                            graph.add_pass({.name = "sky",
                                            .kind = GraphPassKind::Render,
                                            .reads = {scene_world_res, depth_res},
                                            .writes = {scene_world_res, depth_res}});
                        }
                        for (const EffectCallback point :
                             {EffectCallback::PostSky, EffectCallback::PreTransparent,
                              EffectCallback::PostTransparent}) {
                            add_fx_point(point, scene_world_res, depth_res, prepass_normals_res,
                                         has_norm);
                        }
                    }
                    return;
                }
                if (!subsurface && !fx_on && !blending) {
                    std::vector<GraphResource> reads;
                    if (ssao || ssr) {
                        reads.push_back(screen_res);
                    }
                    graph.add_pass({.name = "color",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {scene_world_res, depth_res}});
                    return;
                }
                const bool pre_fx =
                    fx_on && !detail::effects_at(scene, EffectCallback::PreOpaque).empty();
                if (pre_fx) {
                    graph.add_pass({.name = "color_clear",
                                    .kind = GraphPassKind::Render,
                                    .writes = {scene_world_res, depth_res}});
                    add_fx_point(EffectCallback::PreOpaque, scene_world_res, depth_res,
                                 prepass_normals_res, has_norm);
                }
                std::vector<GraphResource> op_reads;
                if (ssao || ssr) {
                    op_reads.push_back(screen_res);
                }
                if (pre_fx) {
                    op_reads.push_back(scene_world_res);
                    op_reads.push_back(depth_res);
                }
                graph.add_pass({.name = "color_opaque",
                                .kind = GraphPassKind::Render,
                                .reads = std::move(op_reads),
                                .writes = {scene_world_res, depth_res}});
                if (subsurface) {
                    const detail::GraphShape sss_shape = sw_color_shape(kFmtHdr, render_size, 8);
                    const GraphResource light = graph.transient("subsurface light", sss_shape);
                    const GraphResource across = graph.transient("subsurface across", sss_shape);
                    graph.add_pass({.name = "subsurface light",
                                    .kind = GraphPassKind::Render,
                                    .reads = {depth_res},
                                    .writes = {light}});
                    graph.add_pass({.name = "subsurface across",
                                    .kind = GraphPassKind::Render,
                                    .reads = {light, depth_res},
                                    .writes = {across}});
                    graph.add_pass({.name = "subsurface down",
                                    .kind = GraphPassKind::Render,
                                    .reads = {across, light, depth_res, scene_world_res},
                                    .writes = {scene_world_res}});
                }
                if (blending) {
                    const GraphResource slots = graph.transient(
                        "mesh blend slots", sw_color_shape(kFmtRgba8, render_size, 4));
                    const GraphResource scr = graph.transient(
                        "mesh blend world", sw_color_shape(kFmtHdr, render_size, 8));
                    graph.add_pass({.name = "mesh blend slots",
                                    .kind = GraphPassKind::Render,
                                    .reads = {depth_res},
                                    .writes = {slots}});
                    graph.add_pass({.name = "mesh blend copy",
                                    .kind = GraphPassKind::Copy,
                                    .reads = {scene_world_res},
                                    .writes = {scr}});
                    graph.add_pass({.name = "mesh blend",
                                    .kind = GraphPassKind::Render,
                                    .reads = {scr, slots, depth_res, scene_world_res},
                                    .writes = {scene_world_res}});
                }
                if (fx_on) {
                    add_fx_point(EffectCallback::PostOpaque, scene_world_res, depth_res,
                                 prepass_normals_res, has_norm);
                }
                const bool post_sky_fx =
                    fx_on && (!detail::effects_at(scene, EffectCallback::PostSky).empty() ||
                              !detail::effects_at(scene, EffectCallback::PreTransparent).empty());
                if (forward_sky && post_sky_fx) {
                    graph.add_pass({.name = "sky",
                                    .kind = GraphPassKind::Render,
                                    .reads = {scene_world_res, depth_res},
                                    .writes = {scene_world_res, depth_res}});
                }
                if (fx_on) {
                    add_fx_point(EffectCallback::PostSky, scene_world_res, depth_res,
                                 prepass_normals_res, has_norm);
                    add_fx_point(EffectCallback::PreTransparent, scene_world_res, depth_res,
                                 prepass_normals_res, has_norm);
                }
                std::vector<GraphResource> bl_reads{scene_world_res, depth_res};
                if (ssao || ssr) {
                    bl_reads.push_back(screen_res);
                }
                graph.add_pass({.name = "color_blended",
                                .kind = GraphPassKind::Render,
                                .reads = std::move(bl_reads),
                                .writes = {scene_world_res, depth_res}});
                if (fx_on) {
                    add_fx_point(EffectCallback::PostTransparent, scene_world_res, depth_res,
                                 prepass_normals_res, has_norm);
                }
            };
            const GraphResource ssr_hist_res = ssr ? graph.import("ssr_history") : kNoRes;
            if (ssr) {
                if (!ssr_primed) {
                    add_color_block(false);
                    graph.add_pass({.name = "ssr_prime_keep",
                                    .kind = GraphPassKind::Render,
                                    .reads = {scene_world_res},
                                    .writes = {ssr_hist_res}});
                }
                add_ssr_block(ssr_hist_res);
            }
            add_color_block(true);
            if (taa) {
                const GraphResource c_last = graph.import("taa_color_last");
                const GraphResource c_next = graph.import("taa_color_next");
                const GraphResource v_last = graph.import("taa_vel_last");
                if (taa_primed) {
                    graph.add_pass(
                        {.name = "taa resolve",
                         .kind = GraphPassKind::Render,
                         .reads = {scene_world_res, prepass_depth_res, motion_res, v_last, c_last},
                         .writes = {c_next}});
                    graph.add_pass({.name = "taa copy",
                                    .kind = GraphPassKind::Copy,
                                    .reads = {c_next},
                                    .writes = {scene_world_res}});
                } else {
                    graph.add_pass({.name = "taa prime",
                                    .kind = GraphPassKind::Copy,
                                    .reads = {scene_world_res},
                                    .writes = {c_next}});
                }
            }
            if (fsr2) {
                const GraphResource reconstructed = graph.import("fsr_reconstructed");
                if (fsr3) {
                    const auto [hw, hh] = detail::fsr3_half_size(scene_w, scene_h);
                    const detail::PostSize half_size{.width = hw, .height = hh};
                    const GraphResource d_depth =
                        graph.transient("fsr3_dd", sw_color_shape(kFmtR16f, render_size, 2));
                    const GraphResource d_motion =
                        graph.transient("fsr3_dm", sw_color_shape(kFmtVel, render_size, 4));
                    const GraphResource f_depth =
                        graph.transient("fsr3_fd", sw_color_shape(kFmtR16f, render_size, 2));
                    const GraphResource f_half =
                        graph.transient("fsr3_fh", sw_color_shape(kFmtVel, half_size, 4));
                    const GraphResource sc =
                        graph.transient("fsr3_sc", sw_color_shape(kFmtR16f, half_size, 2));
                    const GraphResource masks =
                        graph.transient("fsr3_masks", sw_color_shape(kFmtRg8, render_size, 2));
                    const GraphResource inst =
                        graph.transient("fsr3_inst", sw_color_shape(kFmtR16f, render_size, 2));
                    const GraphResource locks =
                        graph.transient("fsr3_locks", sw_color_shape(kFmtR8, display_size, 1));
                    std::array<GraphResource, detail::kFsr3ShadingLevels> lvls{};
                    for (std::uint32_t l = 0; l < detail::kFsr3ShadingLevels; ++l) {
                        const auto [lw, lh] = detail::fsr3_level_size(scene_w, scene_h, l);
                        lvls.at(l) = graph.transient("fsr3_l" + std::to_string(l),
                                                     sw_color_shape(kFmtR16f, {lw, lh}, 2));
                    }
                    const GraphResource hc_last = graph.import("fsr3_hc_last");
                    const GraphResource hc_next = graph.import("fsr3_hc_next");
                    const GraphResource hl_last = graph.import("fsr3_hl_last");
                    const GraphResource hl_next = graph.import("fsr3_hl_next");
                    const GraphResource ha_last = graph.import("fsr3_ha_last");
                    const GraphResource ha_next = graph.import("fsr3_ha_next");
                    const GraphResource hls_last = graph.import("fsr3_hls_last");
                    const GraphResource hls_next = graph.import("fsr3_hls_next");
                    if (fsr_first_frame) {
                        graph.add_pass({.name = "fsr3_clear_history",
                                        .kind = GraphPassKind::Render,
                                        .writes = {hc_last, hl_last, ha_last, hls_last}});
                    }
                    graph.add_pass({.name = "fsr3_prepare",
                                    .kind = GraphPassKind::Render,
                                    .reads = {depth_res, fsr_vel_res, scene_world_res},
                                    .writes = {d_depth, d_motion, f_depth, hl_next}});
                    graph.add_pass({.name = "fsr3_reconstruct_clear",
                                    .kind = GraphPassKind::Compute,
                                    .reads = {d_depth, d_motion},
                                    .writes = {reconstructed}});
                    graph.add_pass({.name = "fsr3_reconstruct_scatter",
                                    .kind = GraphPassKind::Compute,
                                    .reads = {d_depth, d_motion},
                                    .writes = {reconstructed}});
                    graph.add_pass({.name = "fsr3_pyramid",
                                    .kind = GraphPassKind::Render,
                                    .reads = {f_depth, d_motion, hl_next, hl_last},
                                    .writes = {f_half, lvls[0]}});
                    for (std::uint32_t l = 1; l < detail::kFsr3ShadingLevels; ++l) {
                        graph.add_pass({.name = "fsr3_reduce",
                                        .kind = GraphPassKind::Render,
                                        .reads = {lvls.at(l - 1)},
                                        .writes = {lvls.at(l)}});
                    }
                    graph.add_pass({.name = "fsr3_shading_change",
                                    .kind = GraphPassKind::Render,
                                    .reads = {lvls[0], lvls[1], lvls[2]},
                                    .writes = {sc}});
                    graph.add_pass({.name = "fsr3_reactivity",
                                    .kind = GraphPassKind::Render,
                                    .reads = {d_motion, d_depth, sc, ha_last, reconstructed},
                                    .writes = {masks, ha_next}});
                    graph.add_pass({.name = "fsr3_lock",
                                    .kind = GraphPassKind::Render,
                                    .reads = {hl_next},
                                    .writes = {locks}});
                    graph.add_pass({.name = "fsr3_instability",
                                    .kind = GraphPassKind::Render,
                                    .reads = {d_motion, masks, hl_next, hls_last},
                                    .writes = {hls_next, inst}});
                    graph.add_pass(
                        {.name = "fsr3_accumulate",
                         .kind = GraphPassKind::Render,
                         .reads = {scene_world_res, d_motion, inst, f_half, masks, hc_last, locks},
                         .writes = {hc_next}});
                    graph.add_pass({.name = "fsr3_rcas",
                                    .kind = GraphPassKind::Render,
                                    .reads = {hc_next},
                                    .writes = {upscale_world_res}});
                } else {
                    const auto [mw, mh] = detail::fsr2_luma_mip_size(scene_w, scene_h);
                    const GraphResource luma_mip =
                        graph.transient("fsr2_luma", sw_color_shape(kFmtVel, {mw, mh}, 4));
                    const GraphResource d_depth =
                        graph.transient("fsr2_dd", sw_color_shape(kFmtR16f, render_size, 2));
                    const GraphResource lock_luma =
                        graph.transient("fsr2_ll", sw_color_shape(kFmtVel, render_size, 4));
                    const GraphResource prepared =
                        graph.transient("fsr2_prep", sw_color_shape(kFmtHdr, render_size, 8));
                    const GraphResource reactive =
                        graph.transient("fsr2_react", sw_color_shape(kFmtR8, render_size, 1));
                    const GraphResource locks =
                        graph.transient("fsr2_locks", sw_color_shape(kFmtRg8, display_size, 2));
                    const GraphResource hc_last = graph.import("fsr2_hc_last");
                    const GraphResource hc_next = graph.import("fsr2_hc_next");
                    const GraphResource hlk_last = graph.import("fsr2_hlk_last");
                    const GraphResource hlk_next = graph.import("fsr2_hlk_next");
                    const GraphResource hlu_last = graph.import("fsr2_hlu_last");
                    const GraphResource hlu_next = graph.import("fsr2_hlu_next");
                    const GraphResource hm_last = graph.import("fsr2_hm_last");
                    const GraphResource hm_next = graph.import("fsr2_hm_next");
                    if (fsr_first_frame) {
                        graph.add_pass({.name = "fsr2_clear_history",
                                        .kind = GraphPassKind::Render,
                                        .writes = {hc_last, hlk_last, hlu_last, hm_last}});
                    }
                    graph.add_pass({.name = "fsr2_luma",
                                    .kind = GraphPassKind::Render,
                                    .reads = {scene_world_res},
                                    .writes = {luma_mip}});
                    graph.add_pass({.name = "fsr2_dilate",
                                    .kind = GraphPassKind::Render,
                                    .reads = {depth_res, fsr_vel_res, scene_world_res},
                                    .writes = {d_depth, hm_next, lock_luma}});
                    graph.add_pass({.name = "fsr2_reconstruct_clear",
                                    .kind = GraphPassKind::Compute,
                                    .reads = {d_depth, hm_next},
                                    .writes = {reconstructed}});
                    graph.add_pass({.name = "fsr2_reconstruct_scatter",
                                    .kind = GraphPassKind::Compute,
                                    .reads = {d_depth, hm_next},
                                    .writes = {reconstructed}});
                    graph.add_pass({.name = "fsr2_depth_clip",
                                    .kind = GraphPassKind::Render,
                                    .reads = {hm_next, d_depth, scene_world_res, hm_last,
                                              fsr_vel_res, depth_res, reconstructed},
                                    .writes = {prepared, reactive}});
                    graph.add_pass({.name = "fsr2_lock",
                                    .kind = GraphPassKind::Render,
                                    .reads = {lock_luma},
                                    .writes = {locks}});
                    graph.add_pass({.name = "fsr2_accumulate",
                                    .kind = GraphPassKind::Render,
                                    .reads = {hm_next, prepared, reactive, hc_last, hlk_last, locks,
                                              luma_mip, hlu_last},
                                    .writes = {hc_next, hlk_next, hlu_next}});
                    graph.add_pass({.name = "fsr2_rcas",
                                    .kind = GraphPassKind::Render,
                                    .reads = {hc_next},
                                    .writes = {upscale_world_res}});
                }
            }
            if (ssr) {
                graph.add_pass({.name = "ssr_keep_last_frame",
                                .kind = GraphPassKind::Render,
                                .reads = {scene_world_res},
                                .writes = {ssr_hist_res}});
            }
        }

        if (forward) {
            if (!world) {
                graph.add_pass({.name = "forward_clear",
                                .kind = GraphPassKind::Render,
                                .writes = {forward_world_res}});
            }
            add_fx_point(EffectCallback::PostUpscale, forward_world_res, kNoRes, kNoRes, false);
            GraphResource post_src = forward_world_res;
            const GraphResource tonemap_dst = post_tonemap ? ldr_res : frame_res;
            if (detail::uses_dof(scene.post)) {
                const detail::PostSize half{.width = std::max(display_w >> 1U, 1U),
                                            .height = std::max(display_h >> 1U, 1U)};
                std::array<GraphResource, 5> dof{};
                for (std::size_t i = 0; i < dof.size(); ++i) {
                    dof.at(i) = graph.transient(
                        "dof_" + std::to_string(i),
                        sw_color_shape(kFmtHdr, i == 2 || i == 3 ? half : display_size, 8));
                }
                const auto res_of = [&](detail::DofTexture which) {
                    return which == detail::DofTexture::World
                               ? forward_world_res
                               : dof.at(static_cast<std::size_t>(which) - 1);
                };
                for (const detail::DofStep& step :
                     detail::dof_plan(scene.post, display_w, display_h)) {
                    graph.add_pass({.name = "dof",
                                    .kind = GraphPassKind::Render,
                                    .reads = {res_of(step.source), depth_res, forward_world_res},
                                    .writes = {res_of(step.target)}});
                }
                post_src = res_of(detail::DofTexture::Out);
            }
            if (detail::uses_motion_blur(scene)) {
                const GraphResource blur_dst =
                    graph.transient("motion_blur", sw_color_shape(kFmtHdr, display_size, 8));
                std::vector<GraphResource> reads{post_src, depth_res};
                if (has_blur_motion && motion_res != kNoRes) {
                    reads.push_back(motion_res);
                }
                graph.add_pass({.name = "motion_blur",
                                .kind = GraphPassKind::Render,
                                .reads = std::move(reads),
                                .writes = {blur_dst}});
                post_src = blur_dst;
            }
            GraphResource brightness = kNoRes;
            if (scene.post.auto_exposure) {
                const std::vector<detail::PostSize> plan =
                    detail::luminance_plan(display_w, display_h);
                const GraphResource prev_b = graph.import("brightness_prev");
                const GraphResource next_b = graph.import("brightness_next");
                GraphResource src = post_src;
                for (std::size_t i = 0; i < plan.size(); ++i) {
                    const bool is_last = i + 1 == plan.size();
                    const GraphResource lvl =
                        is_last ? next_b
                                : graph.transient("luminance_" + std::to_string(i),
                                                  sw_color_shape(kFmtLuma, plan.at(i), 4));
                    std::vector<GraphResource> reads{src, prev_b};
                    if (i > 0) {
                        reads.push_back(post_src);
                    }
                    graph.add_pass({.name = "luminance",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {lvl}});
                    src = lvl;
                }
                brightness = next_b;
            }
            std::vector<GraphResource> glow_lvls;
            if (scene.post.glow) {
                const detail::GlowPlan plan =
                    detail::forward_glow_plan(scene.post, display_w, display_h);
                for (std::size_t i = 0; i < plan.count; ++i) {
                    const GraphResource h =
                        graph.transient("glow_h", sw_color_shape(kFmtHdr, plan.sizes.at(i), 8));
                    const GraphResource v =
                        graph.transient("glow", sw_color_shape(kFmtHdr, plan.sizes.at(i), 8));
                    graph.add_pass({.name = "glow_h",
                                    .kind = GraphPassKind::Render,
                                    .reads = {i == 0 ? post_src : glow_lvls.back()},
                                    .writes = {h}});
                    std::vector<GraphResource> reads{h};
                    if (brightness != kNoRes) {
                        reads.push_back(brightness);
                    }
                    graph.add_pass({.name = "glow",
                                    .kind = GraphPassKind::Render,
                                    .reads = std::move(reads),
                                    .writes = {v}});
                    glow_lvls.push_back(v);
                }
            }
            std::vector<GraphResource> tm_reads{post_src};
            tm_reads.insert(tm_reads.end(), glow_lvls.begin(), glow_lvls.end());
            if (brightness != kNoRes) {
                tm_reads.push_back(brightness);
            }
            graph.add_pass({.name = "tonemap",
                            .kind = GraphPassKind::Render,
                            .reads = std::move(tm_reads),
                            .writes = {tonemap_dst}});
            if (post_tonemap) {
                add_fx_point(EffectCallback::PostTonemap, ldr_res, kNoRes, kNoRes, false);
                graph.add_pass({.name = "tonemap_blit",
                                .kind = GraphPassKind::Copy,
                                .reads = {ldr_res},
                                .writes = {frame_res}});
            }
        } else if (compat_effects || post) {
            if (!world) {
                graph.add_pass({.name = "compat_clear",
                                .kind = GraphPassKind::Render,
                                .writes = {post_world_res}});
            }
            if (compat_effects) {
                add_fx_point(EffectCallback::PostUpscale, post_world_res, kNoRes, kNoRes, false);
            }
            const GraphResource present = post_tonemap ? ldr_res : frame_res;
            if (post) {
                const auto sizes = detail::glow_sizes(display_w, display_h);
                GraphResource glowed = kNoRes;
                if (scene.post.glow) {
                    std::array<GraphResource, detail::kGlowLevels> down{};
                    down[0] =
                        graph.transient("glow down 0", sw_color_shape(kFmtRgba8, sizes[0], 4));
                    graph.add_pass({.name = "glow filter",
                                    .kind = GraphPassKind::Render,
                                    .reads = {post_world_res},
                                    .writes = {down[0]}});
                    for (std::size_t i = 1; i < detail::kGlowLevels; ++i) {
                        down.at(i) = graph.transient("glow down " + std::to_string(i),
                                                     sw_color_shape(kFmtRgba8, sizes.at(i), 4));
                        graph.add_pass({.name = "glow downsample",
                                        .kind = GraphPassKind::Render,
                                        .reads = {down.at(i - 1)},
                                        .writes = {down.at(i)}});
                    }
                    glowed = down.back();
                    for (std::size_t i = detail::kGlowLevels - 1; i-- > 0;) {
                        const GraphResource up =
                            graph.transient("glow up " + std::to_string(i),
                                            sw_color_shape(kFmtRgba8, sizes.at(i), 4));
                        graph.add_pass({.name = "glow upsample",
                                        .kind = GraphPassKind::Render,
                                        .reads = {glowed},
                                        .writes = {up}});
                        glowed = up;
                    }
                }
                std::vector<GraphResource> reads{post_world_res};
                if (glowed != kNoRes) {
                    reads.push_back(glowed);
                }
                graph.add_pass({.name = "post",
                                .kind = GraphPassKind::Render,
                                .reads = std::move(reads),
                                .writes = {present}});
            } else {
                graph.add_pass({.name = "compat_blit",
                                .kind = GraphPassKind::Copy,
                                .reads = {post_world_res},
                                .writes = {present}});
            }
            if (post_tonemap) {
                add_fx_point(EffectCallback::PostTonemap, ldr_res, kNoRes, kNoRes, false);
                graph.add_pass({.name = "tonemap_blit",
                                .kind = GraphPassKind::Copy,
                                .reads = {ldr_res},
                                .writes = {frame_res}});
            }
        }
        auto compiled = graph.compile();
        if (compiled) {
            graph_report_ = graph.report(compiled.value());
        }
    }

    void run_effect_pass(std::size_t effect_index) {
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
        std::vector<std::array<float, 4>> screen(screen_pixels);
        if (fx.active_hdr != nullptr) {
            for (std::size_t at = 0; at < screen_pixels; ++at) {
                screen[at] = fx.active_hdr->load(at);
            }
        } else if (fx.active_ldr != nullptr) {
            for (std::size_t at = 0; at < screen_pixels; ++at) {
                const std::size_t off = at * 4;
                for (std::size_t c = 0; c < 4; ++c) {
                    screen[at].at(c) = static_cast<float>(fx.active_ldr->pixels[off + c]) / 255.0F;
                }
            }
        } else {
            return;
        }

        std::uint32_t target_w = screen_w;
        std::uint32_t target_h = screen_h;
        if (effect.outputs[0] >= 0) {
            const auto size = fx.texture_sizes.at(static_cast<std::size_t>(effect.outputs[0]));
            target_w = size[0];
            target_h = size[1];
        }

        const bool read_normals =
            fx.active_has_depth && effect.normal_roughness && !fx.active_normals.empty();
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
                    CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                    if (entry != nullptr) {
                        buf = &entry->buffers.at(entry->front);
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
        std::vector<CompositorHistoryEntry*> flip_history;
        std::int32_t screen_out_slot = -1;
        for (std::uint32_t o = 0; o < effect.output_count; ++o) {
            const std::int32_t out_target = effect.outputs.at(o);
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
                    CompositorHistoryEntry* entry = fx.history_entries.at(tex_idx);
                    const auto back = static_cast<std::uint8_t>(1U - entry->front);
                    out_spans.at(o) = entry->buffers.at(back);
                    flip_history.push_back(entry);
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
        for (CompositorHistoryEntry* entry : flip_history) {
            entry->front = static_cast<std::uint8_t>(1U - entry->front);
        }
        if (screen_out_slot >= 0) {
            const std::size_t count = std::size_t{target_w} * target_h;
            if (fx.active_hdr != nullptr) {
                for (std::size_t at = 0; at < count; ++at) {
                    fx.active_hdr->store(at, out_screen[at]);
                }
            } else if (fx.active_ldr != nullptr) {
                for (std::size_t at = 0; at < count; ++at) {
                    const std::size_t off = at * 4;
                    for (std::size_t c = 0; c < 4; ++c) {
                        fx.active_ldr->pixels[off + c] = static_cast<std::uint8_t>(
                            std::lround(std::clamp(out_screen[at].at(c), 0.0F, 1.0F) * 255.0F));
                    }
                }
            }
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
        CompositorHistoryEntry* flip_entry = nullptr;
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
                CompositorHistoryEntry* entry = fx.history_entries.at(target_tex_idx);
                if (entry == nullptr) {
                    return;
                }
                const auto back = static_cast<std::uint8_t>(1U - entry->front);
                dst_buf = &entry->buffers.at(back);
                flip_entry = entry;
                if (!clear_now) {
                    src_buf = &entry->buffers.at(entry->front);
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
                const auto px = static_cast<std::uint32_t>(at % out_target.width());
                const auto py = static_cast<std::uint32_t>(at / out_target.width());
                std::array<std::uint32_t, 2> sample_at{px, py};
                if (size_mismatch && fx.active_width > 0U && fx.active_height > 0U) {
                    sample_at[0] =
                        std::min(static_cast<std::uint32_t>(((static_cast<float>(px) + 0.5F) *
                                                             static_cast<float>(fx.active_width)) /
                                                            static_cast<float>(out_target.width())),
                                 fx.active_width - 1U);
                    sample_at[1] = std::min(
                        static_cast<std::uint32_t>(((static_cast<float>(py) + 0.5F) *
                                                    static_cast<float>(fx.active_height)) /
                                                   static_cast<float>(out_target.height())),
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
            } else {
                fx.transient_written[target_tex_idx] = true;
            }
        }
    }

    void run_effects(const Scene3D& scene, const WorldTarget& target, EffectCallback point,
                     std::span<float> depth, std::span<const float> normals,
                     const detail::MeshCameraUniforms* camera = nullptr,
                     const detail::MeshSceneUniforms* lights = nullptr,
                     const detail::MeshMaps* maps = nullptr,
                     std::vector<ClipVertex>* corners = nullptr) {
        if (!effects_frame_ || (target.hdr == nullptr && target.bytes == nullptr)) {
            return;
        }
        const std::size_t pixels = std::size_t{target.width()} * target.height();
        std::vector<std::array<float, 4>> normal_roughness;
        if (normals.size() >= pixels * 4) {
            normal_roughness.resize(pixels);
            for (std::size_t at = 0; at < pixels; ++at) {
                for (std::size_t c = 0; c < 4; ++c) {
                    normal_roughness[at].at(c) = normals[(at * 4) + c];
                }
            }
        }
        effects_frame_->active_scene = &scene;
        effects_frame_->active_hdr = target.hdr != nullptr ? &target : nullptr;
        effects_frame_->active_ldr = target.hdr == nullptr ? target.bytes : nullptr;
        effects_frame_->active_width = target.width();
        effects_frame_->active_height = target.height();
        effects_frame_->active_depth = depth;
        effects_frame_->active_depth_mut = depth;
        effects_frame_->active_normals = normal_roughness;
        effects_frame_->active_has_depth = detail::effect_point_has_depth(point);
        effects_frame_->active_camera = camera;
        effects_frame_->active_lights = lights;
        effects_frame_->active_maps = maps;
        effects_frame_->active_corners = corners;
        effects_frame_->graph.execute_if(effects_frame_->compiled, [&](std::uint32_t pass) {
            return pass < effects_frame_->pass_callbacks.size() &&
                   effects_frame_->pass_callbacks[pass] == point;
        });
        effects_frame_->active_scene = nullptr;
        effects_frame_->active_hdr = nullptr;
        effects_frame_->active_ldr = nullptr;
        effects_frame_->active_depth_mut = {};
        effects_frame_->active_camera = nullptr;
        effects_frame_->active_lights = nullptr;
        effects_frame_->active_maps = nullptr;
        effects_frame_->active_corners = nullptr;
    }

    void run_tonemap_effects(const Scene3D& scene, Image& target) {
        if (!effects_frame_) {
            return;
        }
        effects_frame_->active_scene = &scene;
        effects_frame_->active_hdr = nullptr;
        effects_frame_->active_ldr = &target;
        effects_frame_->active_width = target.width;
        effects_frame_->active_height = target.height;
        effects_frame_->active_depth = {};
        effects_frame_->active_normals = {};
        effects_frame_->active_has_depth = false;
        effects_frame_->graph.execute_if(effects_frame_->compiled, [&](std::uint32_t pass) {
            return pass < effects_frame_->pass_callbacks.size() &&
                   effects_frame_->pass_callbacks[pass] == EffectCallback::PostTonemap;
        });
        effects_frame_->active_scene = nullptr;
        effects_frame_->active_ldr = nullptr;
    }

    std::vector<float> draw_meshes(const Scene3D& scene, const WorldTarget& target,
                                   const Fsr2Camera* fsr2 = nullptr,
                                   const std::array<float, 2>* sky_jitter = nullptr) {
        const bool deferred_sky = sky_jitter != nullptr;
        std::array<std::uint32_t, 3> fog_size{};
        bool has_fog_sky = false;
        const bool clustered = scene.method == RenderMethod::ForwardPlus;
        if (clustered) {
            decal_atlas_.update(scene);
        }
        const detail::DecalAtlas& decal_atlas = decal_atlas_.atlas();
        const detail::LightClusters clusters =
            clustered ? detail::build_clusters(scene, target.width(), target.height(), &decal_atlas)
                      : detail::LightClusters{};
        std::vector<float> depth(std::size_t{target.width()} * target.height(), 0.0F);
        const bool taa = target.hdr != nullptr && detail::uses_taa(scene);
        TaaHistory* taa_history = nullptr;
        const Mat4 view_projection = multiply(scene.projection, scene.camera);
        detail::MeshCameraUniforms camera = detail::mesh_camera_uniforms(scene);
        if (taa) {
            taa_history = &this->taa_history(frame_.target, target.width(), target.height());
            camera = detail::taa_camera_uniforms(
                scene, detail::taa_jitter(taa_history->frames, target.width(), target.height()),
                taa_history->primed ? taa_history->view_projection : view_projection);
        } else if (fsr2 != nullptr) {
            camera = detail::taa_camera_uniforms(scene, fsr2->jitter, fsr2->previous);
        }
        FrameGenerationState* generation =
            target.hdr != nullptr && detail::uses_frame_generation(scene)
                ? &frame_generation_state(frame_.target)
                : nullptr;
        const bool blurred = target.hdr != nullptr && detail::uses_motion_blur(scene);
        const MotionBlurState* blur = blurred && !taa && fsr2 == nullptr && generation == nullptr
                                          ? &motion_blur_state(frame_.target)
                                          : nullptr;
        Mat4 previous = view_projection;
        if (taa_history != nullptr && taa_history->primed) {
            previous = taa_history->view_projection;
        } else if (fsr2 != nullptr) {
            previous = fsr2->previous;
        } else if (generation != nullptr && generation->primed) {
            previous = generation->view_projection;
        } else if (blur != nullptr && blur->primed) {
            previous = blur->view_projection;
        }
        if ((generation != nullptr || blur != nullptr) && !taa && fsr2 == nullptr) {
            camera = detail::taa_camera_uniforms(scene, {0.0F, 0.0F}, previous);
        }
        const bool motion = taa || fsr2 != nullptr || generation != nullptr || blur != nullptr;
        const bool ssr = target.hdr != nullptr && detail::uses_ssr(scene);
        const bool sdfgi = clustered && scene.sdfgi.enabled && !scene.capture;
        const std::optional<detail::RayGI> gi =
            clustered ? detail::ray_gi(scene) : std::optional<detail::RayGI>{};
        const std::vector<detail::RayShadowLight> traced =
            clustered ? detail::ray_shadow_lights(scene) : std::vector<detail::RayShadowLight>{};
        const std::optional<detail::ManyLights> many =
            clustered && !scene.capture && !clusters.lights.empty() ? detail::many_lights(scene)
                                                                    : std::nullopt;
        const std::optional<detail::RayOcclusion> occlusion = detail::ray_occlusion(scene);
        const std::optional<detail::RayReflection> reflection =
            ssr ? detail::ray_reflection(scene) : std::nullopt;
        const bool uses_rays = !traced.empty() || gi.has_value() || sdfgi || many.has_value() ||
                               occlusion.has_value() || reflection.has_value();
        HzbHistory* hzb_hist = nullptr;
        if (!scene.capture) {
            const bool target_retired = retired_.contains(frame_.target);
            if (uses_rays || cluster_jobs_.empty() || target_retired) {
                forget(hzb_histories_, frame_.target);
            } else {
                hzb_hist = &this->hzb_history(frame_.target, target.width(), target.height());
                if (hzb_hist->primed && hzb_hist->origin_revision != scene.hzb_origin_revision) {
                    hzb_hist->primed = false;
                }
            }
        }
        std::vector<std::pair<std::uint64_t, detail::MeshDraw>> expanded_draws;
        expanded_draws.reserve(cluster_jobs_.size());
        bool any_pass2_pending = false;
        const detail::HzbPyramidView prev_hzb_view =
            hzb_hist != nullptr && hzb_hist->primed
                ? detail::HzbPyramidView{.data = hzb_hist->pyramid,
                                         .width = hzb_hist->width,
                                         .height = hzb_hist->height,
                                         .levels = hzb_hist->levels,
                                         .offsets = hzb_hist->offsets}
                : detail::HzbPyramidView{};
        std::unordered_map<ClusterMeshId, bool> feedback_reset;
        for (SoftwareClusterJob& job : cluster_jobs_) {
            const SoftwareClusterMesh* found = find_cluster_mesh(job.mesh);
            if (found == nullptr) {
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
            const bool want_cut = job.shadows == ShadowCasting::On && effective.enable_culling;
            const std::uint32_t vis_base = want_cut ? capacity : 0U;
            const std::uint32_t vis2_base = vis_base + capacity;
            detail::ClusterCullUniforms uniforms = detail::make_cluster_cull_uniforms(
                data.group_count, data.cluster_count, capacity, 0U, vis_base, 0U, want_cut,
                max_extent, effective);
            const bool hzb_eligible = hzb_hist != nullptr && !block_hzb &&
                                      effective.enable_culling &&
                                      (job.layers & scene.camera_layer_mask) != 0 &&
                                      job.material.transparency != Transparency::Alpha &&
                                      job.material.shader == ShaderId::None &&
                                      job.shadows != ShadowCasting::DoubleSided &&
                                      job.shadows != ShadowCasting::ShadowsOnly;
            const bool use_prev_hzb = hzb_eligible && hzb_hist->primed;
            if (use_prev_hzb) {
                detail::set_cluster_cull_hzb(
                    uniforms, 1U, job.previous, hzb_hist->prev_jittered_vp, prev_hzb_view.width,
                    prev_hzb_view.height, prev_hzb_view.levels, prev_hzb_view.offsets, vis2_base);
            }
            detail::ClusterCullOutput culled =
                detail::cull_clusters(data.groups, data.clusters, data.indices, uniforms,
                                      use_prev_hzb ? &prev_hzb_view : nullptr);
            if (!scene.capture) {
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
                expanded_draws.emplace_back(
                    job.ordinal,
                    make_cluster_draw(
                        data, culled.out_indices, vis_base, culled.vis_args[0], job,
                        (any_culled && job.shadows == ShadowCasting::On) ? ShadowCasting::Off
                                                                         : job.shadows,
                        vis_id, static_cast<std::uint32_t>(vis_id), std::move(ranks)));
            }
            if (any_culled && job.shadows == ShadowCasting::On && culled.cut_args[0] > 0U) {
                const auto cut_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                expanded_draws.emplace_back(
                    job.ordinal, make_cluster_draw(data, culled.out_indices, 0U, culled.cut_args[0],
                                                   job, ShadowCasting::ShadowsOnly, cut_id));
            }
            if (use_prev_hzb && culled.clusters_pending > 0U) {
                job.vis2_mesh_id = static_cast<MeshId>(next_frame_cluster_mesh_++);
                job.uniforms = uniforms;
                job.scratch = std::move(culled.scratch);
                job.out_indices = std::move(culled.out_indices);
                job.vis2_base = vis2_base;
                job.clusters_pending = culled.clusters_pending;
                any_pass2_pending = true;
            }
        }
        merge_expanded_draws(expanded_draws);
        const detail::ShadowPlan plan = detail::plan_shadows(scene, kMaxTextureSize);
        std::vector<float> directional(std::size_t{plan.directional_size} * plan.directional_size,
                                       0.0F);
        std::vector<float> positional(std::size_t{plan.positional_size} * plan.positional_size,
                                      0.0F);
        for (const detail::ShadowPass& pass : plan.passes) {
            draw_shadow_pass(pass, pass.positional ? positional : directional,
                             pass.positional ? plan.positional_size : plan.directional_size);
        }
        detail::MeshMaps maps{.uniforms = plan.uniforms.get(),
                              .directional = {.depths = directional, .size = plan.directional_size},
                              .positional = {.depths = positional, .size = plan.positional_size},
                              .radiance = radiance(scene),
                              .clusters = clustered ? &clusters : nullptr,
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
        const auto lights =
            std::make_unique<detail::MeshSceneUniforms>(detail::mesh_scene_uniforms(scene));
        if (clustered) {
            detail::set_cluster_uniforms(*lights, clusters, &decal_atlas, scene.decals.filter);
        }
        detail::FogVolume fog;
        if (clustered && detail::uses_volumetric_fog(scene)) {
            FogState& state = fog_state(frame_.target);
            const detail::FogUniforms uniforms = detail::volumetric_fog_uniforms(
                scene, *lights, target.width(), target.height(), state.clock);
            const std::array<std::uint32_t, 3> size{uniforms.size[0], uniforms.size[1],
                                                    uniforms.size[2]};
            const std::vector<Float4> items =
                detail::fog_items(scene, target.width(), target.height());
            fog = detail::run_volumetric_fog(
                uniforms,
                {.shadows = plan.uniforms.get(),
                 .directional = maps.directional,
                 .positional = maps.positional,
                 .radiance = maps.radiance,
                 .clusters = &clusters,
                 .voxel_gi = bound(scene.volumetric_fog.voxel_gi_atlas, false).level0(),
                 .items = items},
                state.density, scene.volumetric_fog.settings.use_filter);
            state.density = fog.density;
            detail::set_volumetric_fog(*lights, scene, size);
            maps.fog = fog.fog;
            if (detail::sky_draws(scene)) {
                if (deferred_sky) {
                    fog_size = size;
                    has_fog_sky = true;
                } else {
                    const auto w = static_cast<float>(target.width());
                    const auto h = static_cast<float>(target.height());
                    for (std::uint32_t y = 0; y < target.height(); ++y) {
                        for (std::uint32_t x = 0; x < target.width(); ++x) {
                            const std::size_t at = (std::size_t{y} * target.width()) + x;
                            const Float4 sky = target.load(at);
                            const detail::Float3 seen =
                                detail::fog_sky(fog.fog, size, lights->volumetric_fog,
                                                {(static_cast<float>(x) + 0.5F) / w,
                                                 (static_cast<float>(y) + 0.5F) / h},
                                                {sky[0], sky[1], sky[2]});
                            target.store(at, {seen[0], seen[1], seen[2], sky[3]});
                        }
                    }
                }
            }
        }
        const std::vector<detail::MeshProbeUniforms> probes =
            detail::probe_uniforms(scene.reflections);
        if (lights->reflections[0] > 0.0F) {
            maps.probes = probes;
            maps.probe_cubes = &textures_.at(scene.reflections.atlas).cubes;
        }
        const Mat4 seen_from = multiply(scene.projection, scene.camera);
        const float tie_far =
            scene.projection[10] != 0.0F ? scene.projection[14] / scene.projection[10] : 0.0F;
        const auto tie_layer = [&](float d) {
            if (!(tie_far > 0.0F) || !std::isfinite(tie_far)) {
                return 0;
            }
            return std::clamp(static_cast<int>(std::floor(
                                  d * static_cast<float>(detail::kMeshDepthLayers) / tie_far)),
                              0, detail::kMeshDepthLayers - 1);
        };
        const auto make_depth_tie = [&](std::size_t draw_idx) {
            const detail::MeshDraw& draw = mesh_draws_[draw_idx];
            const SoftwareMesh& draw_mesh = find_mesh(draw.mesh);
            const std::uint32_t tie_mesh = draw_mesh.tie_mesh != 0U
                                               ? draw_mesh.tie_mesh
                                               : static_cast<std::uint32_t>(draw.mesh);
            const float d = detail::mesh_draw_depth(draw, draw_mesh.bounds, scene);
            return DepthTie{.valid = true,
                            .layer = tie_layer(d),
                            .mesh = tie_mesh,
                            .depth = d,
                            .ordinal = mesh_draw_ordinals_[draw_idx],
                            .primitive = 0};
        };
        std::vector<std::size_t> order;
        for (const std::size_t i : detail::mesh_draw_order(
                 std::span<const detail::MeshDraw>(mesh_draws_), scene,
                 [&](std::size_t at) { return find_mesh(mesh_draws_[at].mesh).bounds; })) {
            const detail::MeshDraw& draw = mesh_draws_[i];
            const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
            if (draw.material.shader != ShaderId::None ||
                detail::box_in_view(multiply(seen_from, draw.transform), bounds.low, bounds.high)) {
                order.push_back(i);
            } else if (draw.shadows != ShadowCasting::ShadowsOnly) {
                ++stats_.meshes_culled;
            }
        }
        std::vector<ClipVertex> corners;
        const auto draw_some = [&](std::span<float> buffer, bool opaque, bool transparent,
                                   const auto& shade, std::span<DepthTie> ties = {}) {
            for (const std::size_t index : order) {
                const detail::MeshDraw& draw = mesh_draws_[index];
                const bool blended = draw.material.transparency == Transparency::Alpha;
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    (draw.layers & scene.camera_layer_mask) == 0 ||
                    (blended ? !transparent : !opaque)) {
                    continue;
                }
                const DepthTie tie = !ties.empty() ? make_depth_tie(index) : DepthTie{};
                draw_mesh(draw, camera, *lights, maps, buffer, target, shade, corners, false, ties,
                          tie);
            }
        };
        const auto draw_all = [&](std::span<float> buffer, bool prepass, const auto& shade,
                                  std::span<DepthTie> ties = {}) {
            draw_some(buffer, true, !prepass, shade, ties);
        };
        const auto shade_color = [&](const MeshShader& shader, const MeshFragment& fragment,
                                     std::size_t at) {
            const Material3D& material = *shader.material;
            const bool blended = material.transparency == Transparency::Alpha;
            const auto color = shade_mesh_pixel(shader, fragment,
                                                {static_cast<std::uint32_t>(at % target.width()),
                                                 static_cast<std::uint32_t>(at / target.width())});
            if (!color) {
                return false;
            }
            write_mesh_pixel(material, blended, *color, target, at);
            return !blended;
        };
        detail::SsaoImage ao;
        detail::SsrImage reflections;
        SsrHistory* history = nullptr;
        const detail::SsrCamera seen = detail::ssr_camera(scene);
        const std::size_t pixels = std::size_t{target.width()} * target.height();
        const auto scatter_under_surfaces = [&](std::span<float> buffer) {
            std::vector<float> light(pixels * 4, 0.0F);
            bool scattered = false;
            for (const std::size_t index : order) {
                const detail::MeshDraw& draw = mesh_draws_[index];
                if (draw.shadows == ShadowCasting::ShadowsOnly ||
                    (draw.layers & scene.camera_layer_mask) == 0 ||
                    !detail::draws_subsurface(draw.material)) {
                    continue;
                }
                scattered = true;
                draw_mesh(
                    draw, camera, *lights, maps, buffer, target,
                    [&](const MeshShader& shader, const MeshFragment& fragment, std::size_t at) {
                        Float4 diffuse{};
                        const auto color =
                            shade_mesh_pixel(shader, fragment,
                                             {static_cast<std::uint32_t>(at % target.width()),
                                              static_cast<std::uint32_t>(at / target.width())},
                                             &diffuse);
                        if (color) {
                            for (std::size_t c = 0; c < 4; ++c) {
                                light[(at * 4) + c] = detail::round_half(diffuse.at(c));
                            }
                        }
                        return false;
                    },
                    corners, true);
            }
            if (scattered) {
                const std::vector<float> change =
                    detail::run_subsurface(scene, target.width(), target.height(), light, buffer);
                for (std::size_t at = 0; at < pixels; ++at) {
                    const Float4 was = target.load(at);
                    target.store(at, {was[0] + change[at * 4], was[1] + change[(at * 4) + 1],
                                      was[2] + change[(at * 4) + 2], was[3]});
                }
            }
        };
        const auto blend_meshes = [&](std::span<float> buffer) {
            std::vector<detail::MeshBlendDraw> blend_draws;
            std::vector<std::size_t> blend_at;
            for (const std::size_t index : order) {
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
                blend_draws.push_back(detail::mesh_blend_draw(draw.material, bounds.low,
                                                              bounds.high, draw.transform));
                blend_at.push_back(index);
            }
            const detail::MeshBlendTable table = detail::mesh_blend_table(blend_draws);
            if (std::ranges::none_of(table.slots, [](std::uint32_t slot) { return slot != 0; })) {
                return;
            }
            std::vector<float> slots(pixels * 4, 0.0F);
            for (std::size_t d = 0; d < blend_at.size(); ++d) {
                const std::uint32_t slot = table.slots[d];
                if (slot == 0) {
                    continue;
                }
                const detail::MeshDraw& draw = mesh_draws_[blend_at[d]];
                const detail::Float4 color = detail::mesh_blend_slot_color(slot);
                draw_mesh(
                    draw, camera, *lights, maps, buffer, target,
                    [&](const MeshShader& shader, const MeshFragment& fragment, std::size_t at) {
                        if (shader.material->shader == ShaderId::None &&
                            !shade_mesh_pixel(shader, fragment,
                                              {static_cast<std::uint32_t>(at % target.width()),
                                               static_cast<std::uint32_t>(at / target.width())})) {
                            return false;
                        }
                        std::copy(color.begin(), color.end(),
                                  slots.begin() + static_cast<std::ptrdiff_t>(at * 4));
                        return false;
                    },
                    corners, true);
            }
            std::vector<float> world(pixels * 4);
            for (std::size_t at = 0; at < pixels; ++at) {
                const Float4 was = target.load(at);
                std::copy(was.begin(), was.end(),
                          world.begin() + static_cast<std::ptrdiff_t>(at * 4));
            }
            const std::vector<float> blended = detail::run_mesh_blend(
                detail::mesh_blend_uniforms(scene, target.width(), target.height(), table.largest),
                table.records, world, buffer, slots);
            for (std::size_t at = 0; at < pixels; ++at) {
                target.store(at, {blended[at * 4], blended[(at * 4) + 1], blended[(at * 4) + 2],
                                  blended[(at * 4) + 3]});
            }
        };
        const bool splats = target.hdr != nullptr && !scene.splats.clouds.empty();
        const bool effects = detail::uses_effects(scene);
        detail::SsaoImage normals{
            .width = target.width(), .height = target.height(), .channels = 4, .values = {}};
        bool pass2_done = false;
        bool pass2_merged = false;
        std::vector<float> curr_hzb_pyramid;
        const auto rebuild_order = [&]() {
            std::vector<std::size_t> rebuilt;
            rebuilt.reserve(mesh_draws_.size());
            for (const std::size_t i : detail::mesh_draw_order(
                     std::span<const detail::MeshDraw>(mesh_draws_), scene,
                     [&](std::size_t at) { return find_mesh(mesh_draws_[at].mesh).bounds; })) {
                const detail::MeshDraw& draw = mesh_draws_[i];
                const detail::Bounds& bounds = find_mesh(draw.mesh).bounds;
                if (draw.material.shader != ShaderId::None ||
                    detail::box_in_view(multiply(seen_from, draw.transform), bounds.low,
                                        bounds.high)) {
                    rebuilt.push_back(i);
                }
            }
            order.swap(rebuilt);
        };
        const auto run_hzb_pass2 =
            [&](std::span<const float> pass1_depth) -> std::vector<std::size_t> {
            std::vector<std::size_t> drawn;
            if (pass2_done || !any_pass2_pending) {
                return drawn;
            }
            pass2_done = true;
            const std::uint32_t w = target.width();
            const std::uint32_t h = target.height();
            detail::build_hzb_cpu(pass1_depth, w, h, curr_hzb_pyramid);
            const detail::HzbPyramidView curr_hzb{
                .data = curr_hzb_pyramid,
                .width = w,
                .height = h,
                .levels = detail::hzb_mip_levels(w, h),
                .offsets = detail::hzb_level_offsets(w, h),
            };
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
                    job.uniforms, 2U, job.transform, camera.view_projection, curr_hzb.width,
                    curr_hzb.height, curr_hzb.levels, curr_hzb.offsets, job.vis2_base);
                const detail::ClusterCullOutput res =
                    detail::cull_clusters_pass2(data.clusters, data.indices, job.uniforms, curr_hzb,
                                                job.scratch, job.out_indices);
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
                                count,
                                capacity - static_cast<std::uint32_t>(rescued_indices.size()));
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
                        data, rescued_indices, 0U,
                        static_cast<std::uint32_t>(rescued_indices.size()), job, ShadowCasting::Off,
                        job.vis2_mesh_id, static_cast<std::uint32_t>(job.vis_mesh_id),
                        std::move(rescued_ranks)));
                    mesh_draw_ordinals_.push_back(job.ordinal);
                    drawn.push_back(draw_index);
                }
            }
            if (!drawn.empty()) {
                rebuild_order();
            }
            return drawn;
        };
        const auto merge_hzb_pass2_draws = [&]() {
            if (!pass2_done || pass2_merged) {
                return;
            }
            pass2_merged = true;
            std::vector<bool> drop(mesh_draws_.size(), false);
            bool any_dropped = false;
            for (const SoftwareClusterJob& job : cluster_jobs_) {
                if (job.clusters_pending == 0U) {
                    continue;
                }
                const auto vis_it = job.has_vis_draw ? frame_cluster_meshes_.find(job.vis_mesh_id)
                                                     : frame_cluster_meshes_.end();
                const auto vis2_it = frame_cluster_meshes_.find(job.vis2_mesh_id);
                if (vis_it != frame_cluster_meshes_.end() &&
                    vis2_it != frame_cluster_meshes_.end()) {
                    const std::uint32_t vis_args_at = detail::cluster_vis_args_at(0U);
                    const std::uint32_t drawn_vis = job.scratch[vis_args_at];
                    const std::uint32_t vis_base = job.uniforms.bases[1];
                    SoftwareMesh& vis_mesh = vis_it->second;
                    vis_mesh.indices.assign(
                        job.out_indices.begin() + static_cast<std::ptrdiff_t>(vis_base),
                        job.out_indices.begin() + static_cast<std::ptrdiff_t>(vis_base) +
                            static_cast<std::ptrdiff_t>(drawn_vis));
                    vis_mesh.ranges = {
                        {.first = 0U,
                         .count = static_cast<std::uint32_t>(vis_mesh.indices.size())}};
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
                kept_draws.reserve(mesh_draws_.size());
                kept_ordinals.reserve(mesh_draw_ordinals_.size());
                for (std::size_t i = 0; i < mesh_draws_.size(); ++i) {
                    if (!drop[i]) {
                        kept_draws.push_back(mesh_draws_[i]);
                        kept_ordinals.push_back(mesh_draw_ordinals_[i]);
                    }
                }
                mesh_draws_.swap(kept_draws);
                mesh_draw_ordinals_.swap(kept_ordinals);
                rebuild_order();
            }
        };
        const auto update_hzb_history = [&](std::span<const float> opaque_depth) {
            if (hzb_hist == nullptr) {
                return;
            }
            const std::uint32_t w = target.width();
            const std::uint32_t h = target.height();
            detail::build_hzb_cpu(opaque_depth, w, h, hzb_hist->pyramid);
            hzb_hist->width = w;
            hzb_hist->height = h;
            hzb_hist->levels = detail::hzb_mip_levels(w, h);
            hzb_hist->offsets = detail::hzb_level_offsets(w, h);
            hzb_hist->prev_jittered_vp = camera.view_projection;
            hzb_hist->origin_revision = scene.hzb_origin_revision;
            hzb_hist->primed = true;
        };
        const auto draw_background_sky = [&](std::span<const float> buffer) {
            if (!deferred_sky || !detail::sky_draws(scene)) {
                return;
            }
            const detail::SkyUniforms uniforms =
                detail::sky_uniforms(scene, target.width(), target.height(), *sky_jitter);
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
                    if (has_fog_sky) {
                        const Float4 sky = target.load(at);
                        const detail::Float3 fogged =
                            detail::fog_sky(maps.fog, fog_size, lights->volumetric_fog,
                                            {px / wf, py / hf}, {sky[0], sky[1], sky[2]});
                        target.store(at, {fogged[0], fogged[1], fogged[2], sky[3]});
                    }
                }
            }
        };
        const auto effects_at = [&](EffectCallback point, std::span<float> buffer) {
            run_effects(scene, target, point, buffer, normals.values, &camera, lights.get(), &maps,
                        &corners);
        };
        const auto draw_color = [&](std::span<float> buffer, bool with_effects, bool update_hzb) {
            const bool subsurface = target.hdr != nullptr && detail::uses_subsurface(scene);
            const bool blending = target.hdr != nullptr && detail::uses_mesh_blend(scene);
            const bool effect = with_effects && effects;
            const bool need_hzb_split = update_hzb && hzb_hist != nullptr;
            if (!subsurface && !splats && !effect && !blending && !need_hzb_split) {
                if (deferred_sky && detail::sky_draws(scene)) {
                    draw_some(buffer, true, false, shade_color);
                    draw_background_sky(buffer);
                    draw_some(buffer, false, true, shade_color);
                } else {
                    draw_all(buffer, false, shade_color);
                }
                return;
            }
            if (effect) {
                effects_at(EffectCallback::PreOpaque, buffer);
            }
            std::vector<DepthTie> color_ties;
            if (need_hzb_split && any_pass2_pending && !pass2_done) {
                color_ties.resize(pixels);
            }
            draw_some(buffer, true, false, shade_color, color_ties);
            if (need_hzb_split) {
                const std::vector<std::size_t> pass2_draws = run_hzb_pass2(buffer);
                for (const std::size_t index : pass2_draws) {
                    if ((mesh_draws_[index].layers & scene.camera_layer_mask) == 0) {
                        continue;
                    }
                    const DepthTie tie = !color_ties.empty() ? make_depth_tie(index) : DepthTie{};
                    draw_mesh(mesh_draws_[index], camera, *lights, maps, buffer, target,
                              shade_color, corners, false, color_ties, tie);
                }
                merge_hzb_pass2_draws();
                update_hzb_history(buffer);
            }
            if (subsurface) {
                scatter_under_surfaces(buffer);
            }
            if (blending) {
                blend_meshes(buffer);
            }
            if (effect) {
                effects_at(EffectCallback::PostOpaque, buffer);
            }
            draw_background_sky(buffer);
            if (effect) {
                effects_at(EffectCallback::PostSky, buffer);
                effects_at(EffectCallback::PreTransparent, buffer);
            }
            if (splats) {
                const std::vector<float> blend =
                    detail::run_splats(scene.splats,
                                       {.width = target.width(),
                                        .height = target.height(),
                                        .view_projection = camera.view_projection,
                                        .camera = detail::camera_place(scene.camera)},
                                       buffer, pool_);
                for (std::size_t at = 0; at < pixels; ++at) {
                    const Float4 was = target.load(at);
                    const float showing = blend[(at * 4) + 3];
                    target.store(at, {blend[at * 4] + (was[0] * showing),
                                      blend[(at * 4) + 1] + (was[1] * showing),
                                      blend[(at * 4) + 2] + (was[2] * showing), was[3]});
                }
            }
            draw_some(buffer, false, true, shade_color);
            if (effect) {
                effects_at(EffectCallback::PostTransparent, buffer);
            }
        };
        std::vector<float> prepass_depth;
        std::vector<float> velocity;
        std::vector<float> ray_shadows;
        std::vector<float> ray_reflections;
        std::vector<float> ray_light;
        std::vector<float> sdfgi_light;
        std::vector<float> restir;
        if (lights->ssao[0] != 0.0F || ssr || motion || !traced.empty() || gi || sdfgi || many ||
            detail::effects_need_normals(scene)) {
            prepass_depth.assign(pixels, 0.0F);
            if (motion) {
                velocity.assign(pixels * 2, fsr2 != nullptr ? detail::kInvalidMotion : 0.0F);
            }
            normals.values.assign(pixels * 4, 0.0F);
            const auto shade_prepass = [&](const MeshShader& shader, const MeshFragment& fragment,
                                           std::size_t at) {
                const detail::MeshPixel pixel =
                    mesh_pixel(shader, fragment,
                               {static_cast<std::uint32_t>(at % target.width()),
                                static_cast<std::uint32_t>(at / target.width())});
                const std::optional<Float4> value =
                    detail::mesh_normal_roughness(shader.surface, *shader.scene, pixel);
                if (!value) {
                    return false;
                }
                for (std::size_t c = 0; c < 4; ++c) {
                    normals.values[(at * 4) + c] =
                        static_cast<float>(
                            std::lround(std::clamp(value->at(c), 0.0F, 1.0F) * 255.0F)) /
                        255.0F;
                }
                if (motion) {
                    const auto varying = [&](std::size_t k) {
                        return fragment.varying(kMotionVaryings + k);
                    };
                    const std::array<float, 2> moved =
                        detail::motion_vector({varying(0), varying(1), varying(2), varying(3)},
                                              {varying(4), varying(5), varying(6), varying(7)});
                    velocity[at * 2] = detail::round_half(moved[0]);
                    velocity[(at * 2) + 1] = detail::round_half(moved[1]);
                }
                return true;
            };
            std::vector<DepthTie> prepass_ties;
            if (any_pass2_pending) {
                prepass_ties.resize(pixels);
            }
            draw_all(prepass_depth, true, shade_prepass, prepass_ties);
            const std::vector<std::size_t> pass2_draws = run_hzb_pass2(prepass_depth);
            for (const std::size_t index : pass2_draws) {
                if ((mesh_draws_[index].layers & scene.camera_layer_mask) == 0) {
                    continue;
                }
                const DepthTie tie = !prepass_ties.empty() ? make_depth_tie(index) : DepthTie{};
                draw_mesh(mesh_draws_[index], camera, *lights, maps, prepass_depth, target,
                          shade_prepass, corners, false, prepass_ties, tie);
            }
            merge_hzb_pass2_draws();
            if (!traced.empty() || occlusion || reflection || gi || sdfgi || many) {
                const std::vector<detail::PathMesh> meshes = path_meshes();
                detail::PathScene paths =
                    detail::build_path_scene(scene, meshes, target.width(), target.height(),
                                             detail::forward_clear(frame_.clear));
                apply_path_srgb(paths, meshes);
                PathBindings bindings;
                bind_path_textures(scene, bindings);
                const detail::RayShadowFrame rays = detail::ray_shadow_frame(
                    scene, camera.view_projection, target.width(), target.height());
                if (!traced.empty()) {
                    ray_shadows = detail::run_ray_shadows(paths, &bindings, traced, rays,
                                                          prepass_depth, normals.values, pool_);
                    maps.ray_shadows = ray_shadows;
                    maps.ao_width = target.width();
                    lights->screen[2] = 1.0F;
                }
                if (occlusion) {
                    ao.values = detail::run_ray_occlusion(paths, &bindings, *occlusion, rays,
                                                          prepass_depth, normals.values, pool_);
                }
                if (reflection) {
                    ray_reflections = detail::run_ray_reflections(
                        paths, bindings, *reflection, rays, prepass_depth, normals.values, pool_);
                }
                const std::optional<DenoiserInfo> denoiser =
                    !scene.capture ? choose_denoiser(scene.ray_tracing.denoiser, *this)
                                   : std::nullopt;
                if (gi) {
                    ray_light = detail::run_ray_gi(paths, bindings, *gi, rays, prepass_depth,
                                                   normals.values, pool_, !denoiser.has_value());
                    maps.gi = ray_light;
                    maps.ao_width = target.width();
                    lights->screen[3] = 1.0F;
                }
                if (denoiser && (!traced.empty() || occlusion || reflection || gi)) {
                    const auto pass = [](std::vector<float>& values, bool traces,
                                         std::size_t stride, std::size_t first,
                                         std::size_t channels) {
                        return traces ? NoisyPass{.values = &values,
                                                  .stride = stride,
                                                  .first = first,
                                                  .channels = channels}
                                      : NoisyPass{};
                    };
                    const std::array<NoisyPass, 5> passes{
                        pass(ray_shadows, !traced.empty(), kMaxRayShadowLights, 0, 4),
                        pass(ray_shadows, !traced.empty(), kMaxRayShadowLights, 4, 4),
                        pass(ao.values, occlusion.has_value(), 1, 0, 1),
                        pass(ray_reflections, reflection.has_value(), 4, 0, 4),
                        pass(ray_light, gi.has_value(), 3, 0, 3)};
                    denoise_rays(*denoiser, scene, target.width(), target.height(),
                                 {.depth = prepass_depth,
                                  .normals = normals.values,
                                  .motion = motion ? std::span<const float>(velocity)
                                                   : std::span<const float>{}},
                                 passes);
                }
                if (sdfgi) {
                    detail::SdfgiState& state = sdfgi_state(frame_.target);
                    const detail::Float3 eye{lights->camera[0], lights->camera[1],
                                             lights->camera[2]};
                    detail::update_sdfgi(state, scene, eye, paths, bindings, pool_);
                    sdfgi_light =
                        detail::run_sdfgi(state, eye, rays, prepass_depth, normals.values, pool_);
                    maps.sdfgi = sdfgi_light;
                    maps.ao_width = target.width();
                }
                if (many) {
                    restir = detail::run_restir(restir_state(frame_.target), *many, scene, clusters,
                                                camera.view_projection, paths, &bindings, rays,
                                                prepass_depth, normals.values, pool_);
                    maps.restir = restir;
                    maps.restir_samples = many->samples;
                    maps.ao_width = target.width();
                }
            }
            if (lights->ssao[0] != 0.0F) {
                if (!occlusion) {
                    ao = detail::run_ssao(scene.ssao, scene.projection, target.width(),
                                          target.height(),
                                          {.depth = prepass_depth, .normals = &normals});
                }
                maps.ao = ao.values;
                maps.ao_width = target.width();
            }
            if (reflection) {
                maps.ssr = ray_reflections;
                maps.ao_width = target.width();
            } else if (ssr) {
                history = &ssr_history(frame_.target, scene.ssr.settings, target.width(),
                                       target.height());
                if (!history->primed) {
                    const detail::HdrImage sky = *target.hdr;
                    lights->ssao[3] = 0.0F;
                    std::vector<float> primed(pixels, 0.0F);
                    draw_color(primed, false, false);
                    keep_last_frame(scene, *target.hdr, *history, seen);
                    *target.hdr = sky;
                    lights->ssao[3] = 1.0F;
                }
                const detail::SsrImage ssr_normals{.width = normals.width,
                                                   .height = normals.height,
                                                   .channels = 4,
                                                   .values = normals.values};
                reflections = detail::run_ssr(scene.ssr, seen, history->camera, target.width(),
                                              target.height(),
                                              {.depth = prepass_depth,
                                               .normals = &ssr_normals,
                                               .last_frame = &history->image,
                                               .world = nullptr});
                maps.ssr = reflections.values;
                maps.ao_width = target.width();
            }
        }
        draw_color(depth, true, true);
        if (blurred) {
            blur_motion_ = velocity;
        }
        if (generation != nullptr) {
            const Image& shown = find(frame_.target)->image();
            generation->prepared = detail::prepare_frame_generation(
                {.width = target.width(),
                 .height = target.height(),
                 .depth = prepass_depth,
                 .motion = velocity,
                 .reprojection = detail::reprojection(view_projection, previous),
                 .camera = detail::frame_generation_camera(scene.projection)},
                shown.width, shown.height);
            generation->prepared_now = true;
            if (!scene.frame_generator.empty()) {
                keep_for_generator(*generation, prepass_depth, velocity, target.width(),
                                   target.height());
            }
        }
        if (taa_history != nullptr) {
            resolve_taa(*target.hdr, prepass_depth, std::move(velocity), *taa_history,
                        view_projection);
        } else if (fsr2 != nullptr) {
            *fsr2->velocity = std::move(velocity);
        }
        if (history != nullptr) {
            keep_last_frame(scene, *target.hdr, *history, seen);
        }
        return depth;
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

    static void keep_for_generator(FrameGenerationState& state, std::span<const float> depth,
                                   std::span<const float> motion, std::uint32_t width,
                                   std::uint32_t height) {
        state.kept_width = width;
        state.kept_height = height;
        state.kept_depth.assign(depth.begin(), depth.end());
        state.kept_motion.assign(motion.begin(), motion.end());
        state.kept_now = true;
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
            if (!frame_.scene || !detail::uses_frame_generation(*frame_.scene)) {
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

    Result<Fsr2State*> fsr2_state(TextureId target, const std::array<std::uint32_t, 4>& sizes,
                                  bool fsr3, const std::string& added) {
        fsr3 = fsr3 && added.empty();
        Fsr2State* found = nullptr;
        for (auto& [id, state] : fsr2_states_) {
            if (id == target) {
                found = &state;
            }
        }
        if (found != nullptr && found->sizes == sizes && found->fsr3 == fsr3 &&
            found->added == added) {
            return found;
        }
        if (found == nullptr) {
            found = &fsr2_states_.emplace_back(target, Fsr2State{}).second;
        }
        *found = Fsr2State{};
        found->sizes = sizes;
        found->fsr3 = fsr3;
        if (!added.empty()) {
            const std::optional<UpscalerInfo> info = find_upscaler(added);
            if (info && info->make_temporal) {
                found->temporal = info->make_temporal();
            }
            if (found->temporal == nullptr) {
                return make_error(ErrorCode::InvalidArgument,
                                  "temporal upscaler " + added + " made nothing");
            }
            found->added = added;
        }
        return found;
    }

    static detail::HdrImage upscale_fsr2(const Scene3D& scene, Fsr2State& state,
                                         const Fsr2Camera& camera, const detail::HdrImage& world,
                                         std::span<const float> depth,
                                         std::span<const float> velocity, std::uint32_t width,
                                         std::uint32_t height) {
        const detail::Fsr2Frame frame{.render_width = world.width,
                                      .render_height = world.height,
                                      .display_width = width,
                                      .display_height = height,
                                      .jitter = camera.jitter,
                                      .projection = scene.projection,
                                      .view_projection = multiply(scene.projection, scene.camera),
                                      .previous = camera.previous,
                                      .sharpness = scene.fsr2.value_or(Fsr2Scaling{}).sharpness,
                                      .frame_index = state.clock.frames,
                                      .phases = state.clock.phases};
        detail::HdrImage out{.width = width, .height = height, .pixels = {}};
        out.pixels.resize(std::size_t{width} * height * 4);
        const detail::Fsr2Inputs inputs{.color = world.pixels, .depth = depth, .motion = velocity};
        if (state.temporal != nullptr) {
            upscale_temporal(scene, state, frame, inputs, out);
        } else if (state.fsr3) {
            detail::run_fsr3(detail::fsr3_uniforms(frame, state.jitter), inputs, state.history3,
                             out.pixels);
        } else {
            detail::run_fsr2(detail::fsr2_uniforms(frame), inputs, state.history, out.pixels);
        }
        state.view_projection = multiply(scene.projection, scene.camera);
        state.jitter = camera.jitter;
        return out;
    }

    static void upscale_temporal(const Scene3D& scene, Fsr2State& state,
                                 const detail::Fsr2Frame& frame, const detail::Fsr2Inputs& inputs,
                                 detail::HdrImage& out) {
        const detail::Fsr2Uniforms uniforms = detail::fsr2_uniforms(frame);
        std::vector<float> color(inputs.color.begin(), inputs.color.end());
        std::vector<float> depth(inputs.depth.begin(), inputs.depth.end());
        std::vector<float> motion = detail::run_fsr2_dilate(uniforms, inputs);
        state.output.resize(out.pixels.size(), 0.0F);
        const auto texture = [](std::uint32_t width, std::uint32_t height,
                                std::span<float> pixels) {
            return NativeTexture{.width = width, .height = height, .pixels = pixels};
        };
        const TemporalFrame temporal{
            .device = {.backend = Backend::Software},
            .commands = nullptr,
            .size = {.render_width = frame.render_width,
                     .render_height = frame.render_height,
                     .output_width = frame.display_width,
                     .output_height = frame.display_height},
            .color = texture(frame.render_width, frame.render_height, color),
            .depth = texture(frame.render_width, frame.render_height, depth),
            .motion = texture(frame.render_width, frame.render_height, motion),
            .output = texture(frame.display_width, frame.display_height, state.output),
            .jitter = {uniforms.jitter_scale[0], uniforms.jitter_scale[1]},
            .reset = state.clock.frames == 0,
            .sharpness = frame.sharpness,
            .projection = scene.projection,
            .camera = scene.camera};
        if (auto done = state.temporal->upscale(temporal); !done) {
            log::error("the temporal upscaler failed",
                       {{"upscaler", state.added}, {"error", done.error().message}});
        }
        for (float& value : state.output) {
            value = detail::round_half(value);
        }
        out.pixels = state.output;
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

    detail::MeshDraw make_cluster_draw(const SoftwareClusterMesh& data,
                                       std::span<const std::uint32_t> indices, std::uint32_t base,
                                       std::uint32_t count, const SoftwareClusterJob& job,
                                       ShadowCasting draw_shadows, MeshId sub_id,
                                       std::uint32_t tie_mesh = 0U,
                                       std::vector<std::uint32_t> tri_ranks = {}) {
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
        ++stats_.draws;
        stats_.triangles += count / 3;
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

    static void resolve_taa(detail::HdrImage& world, std::span<const float> depth,
                            std::vector<float> velocity, TaaHistory& history,
                            const Mat4& view_projection) {
        if (history.primed) {
            std::vector<float> resolved(world.pixels.size(), 0.0F);
            detail::run_taa(detail::taa_uniforms(world.width, world.height),
                            {.color = world.pixels,
                             .depth = depth,
                             .velocity = velocity,
                             .last_velocity = history.velocity,
                             .history = history.color.pixels},
                            resolved);
            world.pixels = std::move(resolved);
        }
        history.color = world;
        history.velocity = std::move(velocity);
        history.view_projection = view_projection;
        history.primed = true;
        ++history.frames;
    }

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

    void draw_shadow_pass(const detail::ShadowPass& pass, std::vector<float>& atlas,
                          std::uint32_t size) {
        std::vector<ClipVertex> corners;
        std::vector<detail::GameCorner> game_now;
        std::vector<detail::Float3> game_before;
        for (const detail::MeshDraw& draw : mesh_draws_) {
            const SoftwareMesh& mesh = find_mesh(draw.mesh);
            if (!detail::shadow_pass_draws(pass, draw, mesh.bounds)) {
                continue;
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
            if (game_vertex) {
                game_corners(shader, mesh, false, game_now, game_before);
            }
            corners.clear();
            const std::vector<Vertex3D>& mesh_vertices = mesh.vertex_list();
            for (std::size_t i = 0; i < mesh_vertices.size(); ++i) {
                const Vertex3D& vertex = mesh_vertices[i];
                ClipVertex& out = corners.emplace_back();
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
                    continue;
                }
                const detail::MeshCorner corner =
                    game_vertex ? detail::mesh_vertex({}, instance, game_now[i], game_now[i].world)
                                : detail::mesh_vertex({}, instance, vertex);
                out.clip = detail::shadow_clip(
                    pass.uniforms, {corner.world[0], corner.world[1], corner.world[2], 1.0F});
                put_corner_varyings(out, corner);
            }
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
            const std::span<const std::uint32_t> triangles = mesh.triangles(draw.lod);
            for (std::size_t i = 0; i + 2 < triangles.size(); i += 3) {
                clip_and_draw(
                    {corners[triangles[i]], corners[triangles[i + 1]], corners[triangles[i + 2]]},
                    raster, keep);
            }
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
        std::optional<ShaderVm>& program = shader.game->vertex;
        SLASH_ASSERT(program.has_value(), "the shader has a vertex()");
        if (!program.has_value()) {
            return;
        }
        ShaderVm& vm = *program;
        const std::array<std::span<const std::byte>, 1> uniforms{
            std::as_bytes(std::span(&shader.game_uniforms, 1))};
        const ShaderVm::Textures textures = game_textures(shader);
        const std::vector<Vertex3D>& mesh_vertices = mesh.vertex_list();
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
                        previous && moved ? mesh.previous[first + lane].position : vertex.position;
                    auto& in = lanes.inputs.at(lane);
                    in.at(cpu_spatial::kCornerPosition) = {p[0], p[1], p[2],
                                                           previous ? 1.0F : 0.0F};
                    in.at(cpu_spatial::kCornerNormal) = {vertex.normal[0], vertex.normal[1],
                                                         vertex.normal[2], 0.0F};
                    in.at(cpu_spatial::kCornerTangent) = vertex.tangent;
                    in.at(cpu_spatial::kCornerUv) = {vertex.uv[0], vertex.uv[1], vertex.uv2[0],
                                                     vertex.uv2[1]};
                    for (std::size_t k = 0; k < 4; ++k) {
                        in.at(cpu_spatial::kCornerColor).at(k) =
                            static_cast<float>(vertex.rgba.at(k)) / 255.0F;
                    }
                }
                vm.run(lanes, uniforms, textures);
                for (std::size_t lane = 0; lane < lanes.count; ++lane) {
                    const auto& out = lanes.outputs.at(lane);
                    const auto take3 = [&](std::uint32_t location) {
                        const Float4& value = out.at(location);
                        return detail::Float3{value[0], value[1], value[2]};
                    };
                    if (previous) {
                        before[first + lane] = take3(cpu_spatial::kCornerOutWorld);
                        continue;
                    }
                    const Float4& uv = out.at(cpu_spatial::kCornerOutUv);
                    now[first + lane] = {.world = take3(cpu_spatial::kCornerOutWorld),
                                         .normal = take3(cpu_spatial::kCornerOutNormal),
                                         .tangent = take3(cpu_spatial::kCornerOutTangent),
                                         .binormal = take3(cpu_spatial::kCornerOutBinormal),
                                         .uv = {uv[0], uv[1]},
                                         .uv2 = {uv[2], uv[3]},
                                         .color = out.at(cpu_spatial::kCornerOutColor)};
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
                                .front = front};
        if (shader.game == nullptr) {
            for (std::size_t slot = 0; slot < detail::kMeshTextures; ++slot) {
                if (!detail::mesh_texture_needed(shader.surface, slot)) {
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
    struct Brightness {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::uint64_t version = 0;
        float value = 0.0F;
    };
    std::optional<Brightness> brightness_;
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

std::size_t software_hzb_history_count(const RenderDevice& device) noexcept {
    if (device.backend() != Backend::Software) {
        return 0;
    }
    return static_cast<const SoftwareDevice*>(&device)->hzb_history_count();
}

}

}
