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

// Grains: sand, mud, snow, rubble and flesh as round grains stepped by XPBD (positions moved to
// meet constraints, velocities read back from how far they went). Grains push apart where they
// touch, with friction; glue holds neighbors at their rest distance until stretched past its
// limit, when it tears; plasticity lets glue take a new rest length, so mud and flesh keep a dent;
// clumping makes loose grains stick (wet sand, snow); attachments hold grains to an entity until
// pulled too far. Grains start dormant (following their entity as one rigid piece), attached or
// free, and wake by an activator's sphere or box, by damage.apply, or by infection spreading from
// a moving grain to the dormant grains glued to it. Neighbors come from the fluids'
// NeighborIndex, the work is split by grain over the job pool, each grain gathering its own
// corrections (Jacobi), and the file builds with -ffp-contract=off, so grains step the same bits
// on any number of threads and every platform. 2D grains are 3D ones at z 0.
namespace slash::world {

inline constexpr std::string_view kGrainsSuffix = ".grains.json";
[[nodiscard]] bool is_grains_path(std::string_view path);

// The most grains one Grains3D or Grains2D may hold.
inline constexpr std::size_t kMaxGrains = 65536;

// How a grain moves: with its entity as one rigid piece, held to its place on the entity by a
// spring that breaks, or on its own.
enum class GrainPhase : std::uint8_t { Dormant, Attached, Free };
[[nodiscard]] std::string_view grain_phase_name(GrainPhase phase);
[[nodiscard]] std::optional<GrainPhase> grain_phase_from(std::string_view name);

// What a .grains.json file says (slash-cli schema grains).
struct GrainsRecipe {
    std::string name;
    bool flat = false;          // space "2d"
    float radius = 0.05F;       // grain radius: meters, or pixels in 2D (default 4)
    bool hex = false;           // packing "hex": every other row shifted half a grain
    float density = 1600.0F;    // kg/m^3 (kg/m^2 in 2D, at 100 px a meter)
    int iterations = 4;         // solver passes a substep
    int substeps = 2;           // substeps a tick
    bool cpu_only = false;      // solver "cpu": never a solver set_grains_solver gives
    float friction = 0.5F;      // grain on grain and on colliders, 0 to 1
    float bounce = 0.0F;        // the share of speed into a collider sent back
    float gravity_scale = 1.0F; // how much gravity pulls
    float drag = 0.0F;          // the share of velocity lost a second
    std::size_t max_grains = 8192;
    // Glue: grains within glue_reach spacings of each other when filled are glued.
    float glue_reach = 0.0F;     // 0: no glue (loose sand)
    float glue_stiffness = 1.0F; // the share of a glue link's error fixed a pass
    float glue_break = 0.0F;     // stretch (a share of the rest length) that tears it; 0 never
    float plasticity = 0.0F;     // the share of stretch past yield kept as the new rest, a second
    float yield = 0.1F;          // stretch glue springs back from without changing
    // Clumping: loose touching grains within this share of a spacing pull together.
    float clumping = 0.0F;
    // Attachments.
    GrainPhase start = GrainPhase::Free;
    float attach_stiffness = 0.2F; // the share of the way back to its place taken a pass
    float attach_break = 0.0F;     // distance from its place that breaks it; 0 never
    // Infection: the share of a woken grain's dormant glued neighbors it wakes a second.
    float infection = 0.0F;
    // Look.
    Vec4 color{0.76F, 0.66F, 0.45F, 1.0F};
    float color_jitter = 0.08F;            // how much each grain's shade varies
    Vec4 wound{0.55F, 0.08F, 0.06F, 1.0F}; // grains whose glue tore, faded in by wound_mix
    float wound_mix = 0.0F;
    int upres = 1;             // points each grain draws as (1 to 8), the rest between it and
                               // the grains glued to it
    bool strands = false;      // stretched glue draws as strands between grains
    float strand_width = 0.3F; // a strand's width, a share of a grain's
    bool surface = false;      // 3D: draws as one smooth surface over the grains
    // Effects played where its events happen: grains_torn, grains_detached, grains_woke.
    VfxHooks vfx;
    // Budget: the most grains and neighbor visits a tick; grains.check reports what goes past.
    std::size_t budget_grains = 0;
    std::size_t budget_work = 0;
};

// Validates a .grains.json document (its own fields; extends is followed as it loads).
[[nodiscard]] json::Value grains_schema();
[[nodiscard]] std::vector<json::ValidationError> validate_grains(const json::Value& doc);
// The recipe a document makes, its defaults by space filled in.
[[nodiscard]] Result<GrainsRecipe> parse_grains(const json::Value& doc);
// A recipe read through the world's assets, following extends and with overrides (a merge patch)
// over it; kept while the files stay the same.
[[nodiscard]] Result<std::shared_ptr<const GrainsRecipe>>
load_grains(const World& world, std::string_view path, const json::Value& overrides = {});

// Glue between two grains: the distance it holds them at, and whether it tore.
struct GrainLink {
    std::uint32_t a = 0;
    std::uint32_t b = 0;
    float rest = 0.0F;
    bool broken = false;
};

// One body of grains, kept beside the components by entity ID.
struct Grains {
    std::vector<Vec3f> position;
    std::vector<Vec3f> velocity;
    std::vector<Vec3f> home; // its place in its anchor's space
    std::vector<GrainPhase> phase;
    std::vector<float> shade;          // -1 to 1, by which its color varies
    std::vector<std::uint8_t> wounded; // a link of it tore
    std::vector<Vec2f> uv;             // texture coordinates of the surface it filled nearest
    std::vector<GrainLink> links;
    // Each grain's links: links_of[link_start[i]] up to link_start[i + 1].
    std::vector<std::uint32_t> link_start;
    std::vector<std::uint32_t> links_of;
    bool filled = false;
    std::size_t contacts = 0; // grains touching a collider in the last step
    std::size_t work = 0;     // neighbor visits in the last tick

    [[nodiscard]] std::size_t size() const { return position.size(); }
    // Adds a grain at p (world space) with its place home in its anchor's space.
    void add(Vec3f p, Vec3f home_point, GrainPhase phase_at_start, float shade_value,
             Vec2f uv_value = {});
    // Links the grains within reach of each other (in world space, no farther than reach).
    void glue(float reach, bool flat);
    // Indexes each grain's links again; glue() and the solver call it.
    void index_links();
    [[nodiscard]] std::size_t intact_links() const;
    [[nodiscard]] std::size_t count(GrainPhase phase_of) const;
};

// The shape a body of grains fills, centered on its entity.
enum class GrainsShape : std::uint8_t { Box, Sphere };

// Fills a box of size (or a sphere of size.x across) in place's space with grains packed by the
// recipe, then glues them; seed shades them. Stops at the recipe's (and kMaxGrains') limit.
void fill_grains(const GrainsRecipe& recipe, Grains& grains, GrainsShape shape, Vec3f size,
                 const Affine3D& place, std::uint32_t seed);

// A closed shape grains fill, in its entity's space. 3D: a mesh's triangles (three indices
// each) with a texture coordinate for each position (or none). 2D: an outline, its positions in
// order at z 0 and no indices.
struct GrainsVolume {
    std::vector<Vec3f> positions;
    std::vector<Vec2f> uvs;
    std::vector<std::uint32_t> indices;
};

// Fills the inside of volume (even-odd: a point is inside when a line from it crosses the
// surface an odd number of times) at place with grains packed by the recipe, then glues them.
// In 3D each grain takes the texture coordinates of the point on the surface nearest it.
void fill_grains_volume(const GrainsRecipe& recipe, Grains& grains, const GrainsVolume& volume,
                        const Affine3D& place, std::uint32_t seed);

// Reads the volume of a model a Grains3D with shape "model" fills, by project path.
using GrainsModelReader =
    std::function<Result<std::shared_ptr<const GrainsVolume>>(const std::string& path)>;
// Sets the world's model reader (canvas::install sets one that reads models through assets).
void set_grains_model_reader(World& world, GrainsModelReader reader);

// The volume of a model a Grains3D with shape "model" fills, read through the world's model
// reader; an error when none is set or the model doesn't load.
[[nodiscard]] Result<std::shared_ptr<const GrainsVolume>>
read_grains_model(const World& world, const std::string& path);

// Where a grain at a point (world space) of a radius touches shapes besides physics bodies (the
// particle colliders): the way out and how deep it is.
struct GrainContact {
    bool touched = false;
    Vec3f normal;
    float depth = 0.0F;
};
using GrainsContacts = std::function<GrainContact(Vec3f position, float radius)>;
// Makes, each tick, what a world's 3D grains collide with besides physics bodies.
using GrainsContactSource = std::function<GrainsContacts(const World& world)>;
// Sets it (canvas::install sets one over the world's ParticleCollider*3Ds).
void set_grains_contact_source(World& world, GrainsContactSource source);

// One substep's solver passes, as step_grains hands them to a solver on another processor (a
// GPU's): where the grains would go and were, their phases and attachments' places (each
// attached grain's; the rest unread), their neighbors (kGrainNeighborSlots a grain, the first
// neighbor_counts[i] used), their links (link_start[i] up to link_start[i + 1]: the grain at the
// other end and the rest length, negative when torn), the recipe and the bounds.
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
    const Affine3D* bounds = nullptr; // none when null
    Vec3f bounds_half;
};
// Runs a substep's passes, writing where the grains end into out; false leaves them to the CPU.
using GrainsSolver = std::function<bool(const GrainsPasses& passes, std::vector<Vec3f>& out)>;
// Bodies of this many grains or more use the world's solver when it has one and their recipe's
// solver is "auto".
inline constexpr std::size_t kGrainsSolverFrom = 2048;
// Sets the solver the world's big bodies use (the game sets one over a GPU device that solves
// grains, scene3d::install_grains_solver); an empty one leaves every body to the CPU.
void set_grains_solver(World& world, GrainsSolver solver);

// What one step of grains takes.
struct GrainsStepInputs {
    float seconds = 1.0F / 60.0F;
    Vec3f gravity{0.0F, -9.8F, 0.0F};
    // Where the grains' anchor is (dormant grains ride it; attached ones are pulled to it).
    Affine3D anchor;
    // A box the grains stay in (its world placement and half size), when they have one.
    std::optional<Affine3D> bounds;
    Vec3f bounds_half;
    const FluidHost* host = nullptr;
    // Shapes besides the host's bodies, when given (3D only).
    GrainsContacts contacts;
    // Extra acceleration at a point (wind and physics fields), when given.
    std::function<Vec3f(Vec3f)> acceleration;
    jobs::Pool* pool = nullptr;
    // A solver on another processor for the substeps' passes, when given.
    const GrainsSolver* solver = nullptr;
};

// What a step did: where glue tore (the middle of each link), how many attachments broke and how
// many grains infection woke.
struct GrainsStepReport {
    std::vector<Vec3f> torn;
    std::size_t detached = 0;
    Vec3f detached_middle; // the sum of where they broke free, over detached for the middle
    std::size_t infected = 0;
};

// Steps grains by inputs.seconds (in the recipe's substeps).
GrainsStepReport step_grains(const GrainsRecipe& recipe, Grains& grains,
                             const GrainsStepInputs& inputs);

// Wakes the grains in a sphere (a disc at z 0 in 2D) to phase (from a phase that holds them
// more), pushing them away from center at push (m/s, px/s in 2D). Returns how many woke.
std::size_t wake_grains(Grains& grains, Vec3f center, float radius, GrainPhase to, float push,
                        bool flat);
// The same in a box at place with half sizes half.
std::size_t wake_grains_box(Grains& grains, const Affine3D& place, Vec3f half, GrainPhase to,
                            bool flat);

// The mass of one grain: density times the volume (area in 2D) it stands for.
[[nodiscard]] float grain_mass(const GrainsRecipe& recipe);
// The color grain i draws with: the recipe's, shaded by the grain's jitter and toward the wound
// color where its glue tore.
[[nodiscard]] Vec4 grain_color(const GrainsRecipe& recipe, const Grains& grains, std::size_t i);

// One point a body of grains draws: where, how wide (meters, pixels in 2D) and whose color.
struct GrainDrawPoint {
    Vec3f position;
    float size = 0.0F;
    std::uint32_t grain = 0;
};
// The points grains draw as: each grain, and with the look's upres above 1, that many points a
// grain, the extra ones between it and the grains still glued to it (a loose grain's round it),
// each smaller so the body keeps its bulk and its torn edges stay rough.
void grain_draw_points(const GrainsRecipe& recipe, const Grains& grains,
                       std::vector<GrainDrawPoint>& points);
// One strand of stretched glue: its ends, its width and the grain whose color it takes.
struct GrainStrand {
    Vec3f a;
    Vec3f b;
    float width = 0.0F;
    std::uint32_t grain = 0;
};
// With the look's strands on, each intact glue link stretched a tenth past its rest so its grains
// no longer touch, as a strand between them (none between dormant grains).
void grain_strands(const GrainsRecipe& recipe, const Grains& grains,
                   std::vector<GrainStrand>& strands);

// The grains of a Grains3D or Grains2D, in worlds install_grains readied; null when none.
[[nodiscard]] const Grains* grains_of(const World& world, entt::entity entity);
[[nodiscard]] Grains* grains_of_mut(World& world, entt::entity entity);

// Wakes the grains of every Grains3D (flat false) or Grains2D within radius of at to free,
// pushing them away at push, as damage.apply does: each entity and how many woke, by ID order.
std::vector<std::pair<entt::entity, std::size_t>>
wake_grains_area(World& world, Vec3 at, float radius, bool flat, float push);

// Adds the grains system (priority 958, after the fluids): fills, wakes, steps each Grains3D and
// Grains2D, and emits grains_torn, grains_detached and grains_woke. canvas::install calls it.
void install_grains(World& world);

} // namespace slash::world
