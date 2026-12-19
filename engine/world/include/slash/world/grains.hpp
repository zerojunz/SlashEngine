#pragma once

#include "slash/core/jobs.hpp"
#include "slash/core/json.hpp"
#include "slash/core/json_schema.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/world/fluid.hpp"
#include "slash/world/vfx.hpp"
#include "slash/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::world {

inline constexpr std::string_view kGrainsSuffix = ".grains.json";
[[nodiscard]] bool is_grains_path(std::string_view path);

inline constexpr std::size_t kMaxGrains = 65536;

enum class GrainPhase : std::uint8_t { Dormant, Attached, Free };
[[nodiscard]] std::string_view grain_phase_name(GrainPhase phase);
[[nodiscard]] std::optional<GrainPhase> grain_phase_from(std::string_view name);

struct GrainsRecipe {
    std::string name;
    bool flat = false;
    float radius = 0.05F;
    bool hex = false;
    float density = 1600.0F;
    int iterations = 4;
    int substeps = 2;
    bool cpu_only = false;
    float friction = 0.5F;
    float bounce = 0.0F;
    float gravity_scale = 1.0F;
    float drag = 0.0F;
    std::size_t max_grains = 8192;
    float glue_reach = 0.0F;
    float glue_stiffness = 1.0F;
    float glue_break = 0.0F;
    float plasticity = 0.0F;
    float yield = 0.1F;
    float clumping = 0.0F;
    GrainPhase start = GrainPhase::Free;
    float attach_stiffness = 0.2F;
    float attach_break = 0.0F;
    float infection = 0.0F;
    Vec4 color{0.76F, 0.66F, 0.45F, 1.0F};
    float color_jitter = 0.08F;
    Vec4 wound{0.55F, 0.08F, 0.06F, 1.0F};
    float wound_mix = 0.0F;
    int upres = 1;
    bool strands = false;
    float strand_width = 0.3F;
    bool surface = false;
    VfxHooks vfx;
    std::size_t budget_grains = 0;
    std::size_t budget_work = 0;
};

[[nodiscard]] json::Value grains_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_grains(const json::Value& doc);
[[nodiscard]] Result<GrainsRecipe> parse_grains(const json::Value& doc);
[[nodiscard]] Result<std::shared_ptr<const GrainsRecipe>>
load_grains(const World& world, std::string_view path, const json::Value& overrides = {});

struct GrainLink {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    float rest = 0.0F;
    bool broken = false;
};

struct Grains {
    std::vector<Vec3f> position;
    std::vector<Vec3f> velocity;
    std::vector<Vec3f> home;
    std::vector<GrainPhase> phase;
    std::vector<float> shade;
    std::vector<std::uint8_t> wounded;
    std::vector<Vec2f> uv;
    std::vector<GrainLink> links;
    std::vector<std::uint32_t> link_start;
    std::vector<std::uint32_t> links_of;
    bool filled = false;
    std::size_t contacts = 0;
    std::size_t work = 0;

    [[nodiscard]] std::size_t size() const { return position.size(); }
    void add(Vec3f p, Vec3f home_point, GrainPhase phase_at_start, float shade_value,
             Vec2f uv_value = {});
    void glue(float reach, bool flat);
    void index_links();
    [[nodiscard]] std::size_t intact_links() const;
    [[nodiscard]] std::size_t count(GrainPhase phase_of) const;
};

enum class GrainsShape : std::uint8_t { Box, Sphere };

void fill_grains(const GrainsRecipe& recipe, Grains& grains, GrainsShape shape, Vec3f size,
                 const Affine3D& place, std::uint32_t seed);

struct GrainsVolume {
    std::vector<Vec3f> positions;
    std::vector<Vec2f> uvs;
    std::vector<std::uint32_t> indices;
};

void fill_grains_volume(const GrainsRecipe& recipe, Grains& grains, const GrainsVolume& volume,
                        const Affine3D& place, std::uint32_t seed);

using GrainsModelReader =
    std::function<Result<std::shared_ptr<const GrainsVolume>>(const std::string& path)>;
void set_grains_model_reader(World& world, GrainsModelReader reader);

[[nodiscard]] Result<std::shared_ptr<const GrainsVolume>>
read_grains_model(const World& world, const std::string& path);

struct GrainContact {
    bool touched = false;
    Vec3f normal;
    float depth = 0.0F;
};
using GrainsContacts = std::function<GrainContact(Vec3f position, float radius)>;
using GrainsContactSource = std::function<GrainsContacts(const World& world)>;
void set_grains_contact_source(World& world, GrainsContactSource source);

inline constexpr std::size_t kGrainNeighborSlots = 32;
struct GrainsPasses {
    std::span<const Vec3f> predicted;
    std::span<const Vec3f> position;
    std::span<const GrainPhase> phase;
    std::span<const Vec3f> target;
    std::span<const std::uint32_t> neighbors;
    std::span<const std::uint8_t> neighbor_counts;
    std::span<const std::uint32_t> link_start;
    std::span<const std::uint32_t> link_other;
    std::span<const float> link_rest;
    const GrainsRecipe* recipe = nullptr;
    const Affine3D* bounds = nullptr;
    Vec3f bounds_half;
};
using GrainsSolver = std::function<bool(const GrainsPasses& passes, std::vector<Vec3f>& out)>;
inline constexpr std::size_t kGrainsSolverFrom = 2048;
void set_grains_solver(World& world, GrainsSolver solver);

struct GrainsStepInputs {
    float seconds = 1.0F / 60.0F;
    Vec3f gravity{0.0F, -9.8F, 0.0F};
    Affine3D anchor;
    std::optional<Affine3D> bounds;
    Vec3f bounds_half;
    const FluidHost* host = nullptr;
    GrainsContacts contacts;
    std::function<Vec3f(Vec3f)> acceleration;
    jobs::Pool* pool = nullptr;
    const GrainsSolver* solver = nullptr;
};

struct GrainsStepReport {
    std::vector<Vec3f> torn;
    std::size_t detached = 0;
    Vec3f detached_middle;
    std::size_t infected = 0;
};

GrainsStepReport step_grains(const GrainsRecipe& recipe, Grains& grains,
                             const GrainsStepInputs& inputs);

std::size_t wake_grains(Grains& grains, Vec3f center, float radius, GrainPhase to, float push,
                        bool flat);
std::size_t wake_grains_box(Grains& grains, const Affine3D& place, Vec3f half, GrainPhase to,
                            bool flat);

[[nodiscard]] float grain_mass(const GrainsRecipe& recipe);
[[nodiscard]] Vec4 grain_color(const GrainsRecipe& recipe, const Grains& grains, std::size_t i);

struct GrainDrawPoint {
    Vec3f position;
    float size = 0.0F;
    std::uint32_t grain = 0;
};
void grain_draw_points(const GrainsRecipe& recipe, const Grains& grains,
                       std::vector<GrainDrawPoint>& points);
struct GrainStrand {
    Vec3f a;
    Vec3f b;
    float width = 0.0F;
    std::uint32_t grain = 0;
};
void grain_strands(const GrainsRecipe& recipe, const Grains& grains,
                   std::vector<GrainStrand>& strands);

[[nodiscard]] const Grains* grains_of(const World& world, entt::entity entity);
[[nodiscard]] Grains* grains_of_mut(World& world, entt::entity entity);

std::vector<std::pair<entt::entity, std::size_t>>
wake_grains_area(World& world, Vec3 at, float radius, bool flat, float push);

void install_grains(World& world);

}
