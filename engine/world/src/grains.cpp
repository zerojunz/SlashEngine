#include "slash/world/grains.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/assert.hpp"
#include "slash/core/log.hpp"
#include "slash/world/components.hpp"
#include "slash/world/particle_sim.hpp"
#include "slash/world/physics_field.hpp"
#include "slash/world/ragdoll.hpp"
#include "slash/world/tree2d.hpp"
#include "slash/world/tree3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world {

namespace {

constexpr std::string_view kSchema = R"({
  "$schema": "https://json-schema.org/draft/2020-12/schema",
  "title": "SlashEngine grains",
  "description": "Sand, mud, snow, rubble or flesh as round grains stepped by XPBD: they touch with friction, glue that tears holds them, plasticity keeps dents and clumping sticks loose grains.",
  "type": "object",
  "additionalProperties": false,
  "required": ["format"],
  "properties": {
    "format": {"const": 1},
    "extends": {"type": "string", "pattern": "\\.grains\\.json$", "description": "A .grains.json file this one changes, as a JSON Merge Patch."},
    "name": {"type": "string", "description": "What it is called."},
    "space": {"enum": ["3d", "2d"], "description": "3d (meters) or 2d (pixels, seen from the side). Default 3d."},
    "grain_radius": {"type": "number", "exclusiveMinimum": 0, "description": "Each grain's radius; grains sit twice this apart at rest. Default 0.05 m, or 4 px in 2D."},
    "solver": {"enum": ["auto", "cpu"], "description": "Where its solver passes run: auto, on the GPU when the game's device solves grains and the body holds 2048 grains or more, else the CPU; cpu, always the CPU, the same bits on every machine. Default auto."},
    "packing": {"enum": ["cubic", "hex"], "description": "How grains fill a shape: cubic rows, or hex, every other row shifted half a grain. Default cubic."},
    "density": {"type": "number", "exclusiveMinimum": 0, "description": "Mass a cubic meter (a square meter in 2D, at 100 px a meter). Default 1600."},
    "iterations": {"type": "integer", "minimum": 1, "maximum": 16, "description": "Solver passes a substep. Default 4."},
    "substeps": {"type": "integer", "minimum": 1, "maximum": 8, "description": "Substeps a tick. Default 2."},
    "friction": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much grains grip each other and colliders: 0.2 snow, 0.6 sand. Default 0.5."},
    "bounce": {"type": "number", "minimum": 0, "maximum": 1, "description": "The share of speed into a collider sent back. Default 0."},
    "gravity_scale": {"type": "number", "description": "How much gravity pulls them. Default 1."},
    "drag": {"type": "number", "minimum": 0, "description": "The share of velocity lost a second. Default 0."},
    "max_grains": {"type": "integer", "minimum": 1, "maximum": 65536, "description": "The most grains it holds. Default 8192."},
    "glue": {
      "type": "object", "additionalProperties": false,
      "description": "Links between grains that hold them at their rest distance until stretched too far.",
      "properties": {
        "reach": {"type": "number", "minimum": 0, "maximum": 3, "description": "Grains within this many spacings of each other when filled are glued. 1.5 links a grain to its nearest and diagonal neighbors. Default 0: no glue."},
        "stiffness": {"type": "number", "exclusiveMinimum": 0, "maximum": 1, "description": "The share of a link's error fixed a pass: 1 rigid, 0.1 rubbery. Default 1."},
        "break": {"type": "number", "minimum": 0, "description": "The stretch, as a share of the rest length, that tears a link. Default 0: never."},
        "plasticity": {"type": "number", "minimum": 0, "description": "The share of stretch past yield a link keeps as its new rest length, a second, so dents stay. Default 0."},
        "yield": {"type": "number", "minimum": 0, "description": "The stretch a link springs back from without changing. Default 0.1."}
      }
    },
    "clumping": {"type": "number", "minimum": 0, "maximum": 1, "description": "How hard loose grains near each other pull together: wet sand, snow. Default 0."},
    "attachment": {
      "type": "object", "additionalProperties": false,
      "description": "How grains hold to their place on their entity (or its attach_to).",
      "properties": {
        "start": {"enum": ["dormant", "attached", "free"], "description": "How grains start: dormant (moving with the entity as one piece until woken), attached (pulled to their place by a spring that breaks) or free. Default free."},
        "stiffness": {"type": "number", "exclusiveMinimum": 0, "maximum": 1, "description": "The share of the way back to its place an attached grain takes a pass. Default 0.2."},
        "break": {"type": "number", "minimum": 0, "description": "The distance from its place that frees an attached grain, in meters (pixels in 2D). Default 0: never."}
      }
    },
    "infection": {"type": "number", "minimum": 0, "description": "The share of a woken grain's dormant glued neighbors it wakes a second, so waking spreads through a body. Default 0."},
    "look": {
      "type": "object", "additionalProperties": false,
      "description": "How it draws.",
      "properties": {
        "color": {"$ref": "#/$defs/color", "description": "Its color. Default sand, [0.76, 0.66, 0.45, 1]."},
        "color_jitter": {"type": "number", "minimum": 0, "maximum": 1, "description": "How much each grain's shade varies. Default 0.08."},
        "wound": {"$ref": "#/$defs/color", "description": "The color grains whose glue tore turn toward. Default [0.55, 0.08, 0.06, 1]."},
        "wound_mix": {"type": "number", "minimum": 0, "maximum": 1, "description": "How far torn grains turn toward the wound color. Default 0."},
        "upres": {"type": "integer", "minimum": 1, "maximum": 8, "description": "Points each grain draws as: the grain and the rest between it and the grains glued to it, each smaller, for finer detail than the solver steps. Default 1."},
        "strands": {"type": "boolean", "description": "Whether glue stretched so its grains no longer touch draws as strands between them, as flesh and cheese do. Default false."},
        "strand_width": {"type": "number", "exclusiveMinimum": 0, "maximum": 1, "description": "A strand's width, a share of a grain's. Default 0.3."},
        "surface": {"type": "boolean", "description": "3D: whether the grains draw as one smooth surface over them, with the texture coordinates of the model they filled, instead of a disc each. Default false."}
      }
    },
    "budget": {
      "type": "object", "additionalProperties": false,
      "description": "What it may cost; grains.check reports what goes past.",
      "properties": {
        "grains": {"type": "integer", "minimum": 0, "description": "The most grains."},
        "work": {"type": "integer", "minimum": 0, "description": "The most neighbor visits a tick (the solver's work, the same on every machine)."}
      }
    }
  },
  "$defs": {
    "color": {"type": "array", "items": {"type": "number", "minimum": 0}, "minItems": 3, "maxItems": 4}
  }
})";

// The most neighbors a grain looks at: a packed grain has 12 touching in 3D.
constexpr std::size_t kMaxNeighbors = kGrainNeighborSlots;

float number(const json::Value* value, float fallback) {
    return value != nullptr && value->is_number() ? static_cast<float>(value->as_double())
                                                  : fallback;
}

Vec4 color_of(const json::Value* value, Vec4 fallback) {
    if (value == nullptr || !value->is_array()) {
        return fallback;
    }
    const json::Array& items = value->as_array();
    Vec4 out = fallback;
    out.x = static_cast<float>(items[0].as_double());
    out.y = static_cast<float>(items[1].as_double());
    out.z = static_cast<float>(items[2].as_double());
    out.w = items.size() > 3 ? static_cast<float>(items[3].as_double()) : 1.0F;
    return out;
}

float dot(Vec3f a, Vec3f b) {
    return (a.x * b.x) + (a.y * b.y) + (a.z * b.z);
}

float length(Vec3f v) {
    return std::sqrt(dot(v, v));
}

std::uint32_t mix(std::uint32_t x) {
    x ^= x >> 16U;
    x *= 0x7FEB352DU;
    x ^= x >> 15U;
    x *= 0x846CA68BU;
    x ^= x >> 16U;
    return x;
}

// A value from 0 to 1 from a hash.
float unit(std::uint32_t h) {
    return static_cast<float>(mix(h) >> 8U) * (1.0F / 16777216.0F);
}

std::uint32_t hash_text(std::string_view text) {
    std::uint32_t h = 2166136261U;
    for (const char c : text) {
        h = (h ^ static_cast<unsigned char>(c)) * 16777619U;
    }
    return h;
}

Vec3f apply(const Affine3D& place, Vec3f p) {
    return to_float(place.apply(Vec3{p.x, p.y, p.z}));
}

template <typename Task>
void each(std::size_t n, jobs::Pool* pool, const Task& task) {
    if (pool != nullptr && n > 256) {
        pool->parallel_for(n, task);
    } else {
        for (std::size_t i = 0; i < n; ++i) {
            task(i);
        }
    }
}

// Keeps a point in the bounds' box, returning the way out when it was moved.
std::optional<Vec3f> keep_in(const GrainsStepInputs& inputs, Vec3f& p, float radius, bool flat) {
    if (!inputs.bounds) {
        return std::nullopt;
    }
    const Affine3D& place = *inputs.bounds;
    Vec3f local = apply(place.inverse(), p);
    const Vec3f half = inputs.bounds_half;
    Vec3f normal;
    bool moved = false;
    bool touching = false;
    // A grain resting on a wall, within a hundredth of a radius of it, touches it (so the wall's
    // friction holds it) though the passes before already put it there.
    const float skin = 0.01F * radius;
    const auto clamp_axis = [&](float& value, float extent, Vec3f axis) {
        const float limit = std::max(extent - radius, 0.0F);
        if (value >= limit - skin) {
            moved = moved || value > limit;
            value = std::min(value, limit);
            normal = normal - axis;
            touching = true;
        } else if (value <= -limit + skin) {
            moved = moved || value < -limit;
            value = std::max(value, -limit);
            normal = normal + axis;
            touching = true;
        }
    };
    clamp_axis(local.x, half.x, {1.0F, 0.0F, 0.0F});
    clamp_axis(local.y, half.y, {0.0F, 1.0F, 0.0F});
    if (!flat) {
        clamp_axis(local.z, half.z, {0.0F, 0.0F, 1.0F});
    }
    if (!touching) {
        return std::nullopt;
    }
    if (moved) {
        p = apply(place, local);
    }
    if (flat) {
        p.z = 0.0F;
    }
    const Vec3f way = apply(place, normal) - apply(place, Vec3f{});
    const float n = length(way);
    return n > 1e-9F ? way * (1.0F / n) : Vec3f{};
}

// Each grain's neighbors within reach, the first kMaxNeighbors in the index's order.
struct Neighbors {
    std::vector<std::uint32_t> list;
    std::vector<std::uint8_t> count;

    void build(std::span<const Vec3f> points, float reach, bool flat, jobs::Pool* pool) {
        NeighborIndex index;
        index.build(points, reach, flat);
        const std::size_t n = points.size();
        list.assign(n * kMaxNeighbors, 0);
        count.assign(n, 0);
        const float reach2 = reach * reach;
        each(n, pool, [&](std::size_t i) {
            std::size_t found = 0;
            const Vec3f p = points[i];
            index.around(p, [&](std::uint32_t j) {
                if (found >= kMaxNeighbors || j == i) {
                    return;
                }
                const Vec3f d = p - points[j];
                if (dot(d, d) < reach2) {
                    list[(i * kMaxNeighbors) + found] = j;
                    ++found;
                }
            });
            count[i] = static_cast<std::uint8_t>(found);
        });
    }

    [[nodiscard]] std::span<const std::uint32_t> of(std::size_t i) const {
        return {list.data() + (i * kMaxNeighbors), count[i]};
    }
};

float inverse_mass(GrainPhase phase) {
    return phase == GrainPhase::Dormant ? 0.0F : 1.0F;
}

// Glue tears past its break and, before the solve, gives past its yield; attachments break past
// theirs before the solve, so a grain yanked far is let go before it is pulled.
void strain(const GrainsRecipe& recipe, Grains& grains, std::span<const Vec3f> at,
            const GrainsStepInputs& inputs, float dt, bool before, GrainsStepReport& report) {
    for (GrainLink& link : grains.links) {
        if (link.broken) {
            continue;
        }
        const float distance = length(at[link.a] - at[link.b]);
        const float stretch = (distance - link.rest) / std::max(link.rest, 1e-9F);
        if (recipe.glue_break > 0.0F && stretch > recipe.glue_break) {
            link.broken = true;
            grains.wounded[link.a] = 1;
            grains.wounded[link.b] = 1;
            report.torn.push_back((at[link.a] + at[link.b]) * 0.5F);
        } else if (before && recipe.plasticity > 0.0F && std::abs(stretch) > recipe.yield) {
            const float give = stretch > 0.0F ? recipe.yield : -recipe.yield;
            const float target = distance / (1.0F + give);
            link.rest += (target - link.rest) * std::min(1.0F, recipe.plasticity * dt);
        }
    }
    if (before && recipe.attach_break > 0.0F) {
        for (std::size_t i = 0; i < grains.size(); ++i) {
            if (grains.phase[i] == GrainPhase::Attached &&
                length(at[i] - apply(inputs.anchor, grains.home[i])) > recipe.attach_break) {
                grains.phase[i] = GrainPhase::Free;
                ++report.detached;
                report.detached_middle = report.detached_middle + at[i];
            }
        }
    }
}

// Whether a grain still has glue holding it to another.
bool glued(const Grains& grains, std::size_t i) {
    for (std::uint32_t k = grains.link_start[i]; k < grains.link_start[i + 1]; ++k) {
        if (!grains.links[grains.links_of[k]].broken) {
            return true;
        }
    }
    return false;
}

// Hands a substep's passes to inputs' solver, if it has one; true when it ran them, predicted then
// holding where the grains end.
bool solve_elsewhere(const GrainsRecipe& recipe, const Grains& grains,
                     const GrainsStepInputs& inputs, const Neighbors& neighbors,
                     std::vector<Vec3f>& predicted) {
    if (inputs.solver == nullptr || !*inputs.solver) {
        return false;
    }
    const std::size_t n = grains.size();
    std::vector<Vec3f> target(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (grains.phase[i] == GrainPhase::Attached) {
            target[i] = apply(inputs.anchor, grains.home[i]);
        }
    }
    std::vector<std::uint32_t> other(grains.links_of.size());
    std::vector<float> rest(grains.links_of.size());
    for (std::size_t i = 0; i < n; ++i) {
        for (std::uint32_t k = grains.link_start[i]; k < grains.link_start[i + 1]; ++k) {
            const GrainLink& link = grains.links[grains.links_of[k]];
            other[k] = link.a == i ? link.b : link.a;
            rest[k] = link.broken ? -1.0F : link.rest;
        }
    }
    GrainsPasses passes;
    passes.predicted = predicted;
    passes.position = grains.position;
    passes.phase = grains.phase;
    passes.target = target;
    passes.neighbors = neighbors.list;
    passes.neighbor_counts = neighbors.count;
    passes.link_start = grains.link_start;
    passes.link_other = other;
    passes.link_rest = rest;
    passes.recipe = &recipe;
    passes.bounds = inputs.bounds ? &*inputs.bounds : nullptr;
    passes.bounds_half = inputs.bounds_half;
    std::vector<Vec3f> out;
    if (!(*inputs.solver)(passes, out) || out.size() != n) {
        return false;
    }
    predicted = std::move(out);
    return true;
}

void substep(const GrainsRecipe& recipe, Grains& grains, const GrainsStepInputs& inputs, float dt,
             GrainsStepReport& report) {
    const std::size_t n = grains.size();
    const bool flat = recipe.flat;
    const float spacing = 2.0F * recipe.radius;
    const float reach = spacing * (recipe.clumping > 0.0F ? 1.5F : 1.0F);
    jobs::Pool* pool = inputs.pool;

    // Forces, then where each grain would go; dormant grains ride their anchor.
    std::vector<Vec3f> predicted(n);
    each(n, pool, [&](std::size_t i) {
        if (grains.phase[i] == GrainPhase::Dormant) {
            const Vec3f target = apply(inputs.anchor, grains.home[i]);
            grains.velocity[i] = (target - grains.position[i]) * (1.0F / dt);
            predicted[i] = target;
            return;
        }
        Vec3f a = inputs.gravity * recipe.gravity_scale;
        if (inputs.acceleration) {
            a = a + inputs.acceleration(grains.position[i]);
        }
        Vec3f v = grains.velocity[i] + (a * dt);
        v = v * std::max(0.0F, 1.0F - (recipe.drag * dt));
        if (flat) {
            v.z = 0.0F;
        }
        grains.velocity[i] = v;
        predicted[i] = grains.position[i] + (v * dt);
    });

    strain(recipe, grains, predicted, inputs, dt, true, report);

    Neighbors neighbors;
    neighbors.build(predicted, reach, flat, pool);
    std::size_t visits = 0;
    for (std::size_t i = 0; i < n; ++i) {
        visits += neighbors.count[i];
    }

    std::vector<Vec3f> delta(n);
    const bool solved = solve_elsewhere(recipe, grains, inputs, neighbors, predicted);
    for (int iteration = 0; iteration < (solved ? 0 : recipe.iterations); ++iteration) {
        each(n, pool, [&](std::size_t i) {
            delta[i] = {};
            const float wi = inverse_mass(grains.phase[i]);
            if (wi <= 0.0F) {
                return;
            }
            const Vec3f p = predicted[i];
            const Vec3f moved_i = p - grains.position[i];
            Vec3f d;
            int constraints = 0;
            // Friction is averaged over the contacts alone, so glue doesn't thin it out.
            Vec3f grip_fix;
            int gripping = 0;
            // Contacts, with friction, and clumping between loose grains.
            for (const std::uint32_t j : neighbors.of(i)) {
                const Vec3f r = p - predicted[j];
                const float distance = length(r);
                if (distance <= 1e-9F) {
                    continue;
                }
                const Vec3f normal = r * (1.0F / distance);
                const float wj = inverse_mass(grains.phase[j]);
                const float share = wi / (wi + wj);
                if (distance < spacing) {
                    const float depth = spacing - distance;
                    const Vec3f fix = normal * (depth * share);
                    // Friction: take back the grains' sliding past each other this substep, all of
                    // it while it is within the grip, the grip's worth past it.
                    const Vec3f slide_all = moved_i - (predicted[j] - grains.position[j]);
                    const Vec3f slide = slide_all - (normal * dot(slide_all, normal));
                    const float slid = length(slide);
                    if (slid > 1e-9F && recipe.friction > 0.0F) {
                        const float grip = recipe.friction * depth;
                        const float taken = slid <= grip ? 1.0F : grip / slid;
                        grip_fix = grip_fix - (slide * (taken * share));
                        ++gripping;
                    }
                    d = d + fix;
                    ++constraints;
                } else if (recipe.clumping > 0.0F && grains.phase[i] == GrainPhase::Free &&
                           grains.phase[j] == GrainPhase::Free) {
                    d = d - (normal * ((distance - spacing) * recipe.clumping * share));
                    ++constraints;
                }
            }
            // Glue.
            for (std::uint32_t k = grains.link_start[i]; k < grains.link_start[i + 1]; ++k) {
                const GrainLink& link = grains.links[grains.links_of[k]];
                if (link.broken) {
                    continue;
                }
                const std::uint32_t j = link.a == i ? link.b : link.a;
                const Vec3f r = p - predicted[j];
                const float distance = length(r);
                if (distance <= 1e-9F) {
                    continue;
                }
                const float wj = inverse_mass(grains.phase[j]);
                const float share = wi / (wi + wj);
                d = d - (r * ((distance - link.rest) / distance * share * recipe.glue_stiffness));
                ++constraints;
            }
            // Attachment.
            if (grains.phase[i] == GrainPhase::Attached) {
                d = d + ((apply(inputs.anchor, grains.home[i]) - p) * recipe.attach_stiffness);
                ++constraints;
            }
            if (constraints > 0) {
                // Jacobi averaging, over-relaxed a little.
                delta[i] = d * std::min(1.0F, 1.5F / static_cast<float>(constraints));
            }
            if (gripping > 0) {
                delta[i] = delta[i] + (grip_fix * (1.0F / static_cast<float>(gripping)));
            }
        });
        each(n, pool, [&](std::size_t i) {
            predicted[i] = predicted[i] + delta[i];
            if (flat) {
                predicted[i].z = 0.0F;
            }
            if (grains.phase[i] != GrainPhase::Dormant) {
                (void)keep_in(inputs, predicted[i], recipe.radius, flat);
            }
        });
    }

    // Colliders: the host's bodies and walls, then the bounds.
    std::vector<std::optional<FluidContact>> contacts;
    if (inputs.host != nullptr && inputs.host->collide) {
        inputs.host->collide(predicted, recipe.radius, contacts);
    }
    contacts.resize(n);
    std::size_t touching = 0;
    const float mass = grain_mass(recipe);
    for (std::size_t i = 0; i < n; ++i) {
        if (grains.phase[i] == GrainPhase::Dormant) {
            grains.position[i] = predicted[i];
            continue;
        }
        std::optional<FluidContact> contact = contacts[i];
        if (contact && contact->depth > 0.0F) {
            predicted[i] = predicted[i] + (contact->normal * contact->depth);
            if (flat) {
                predicted[i].z = 0.0F;
            }
        }
        if (inputs.contacts && !flat) {
            // The particle colliders: out of them, gripped by them as by a still body.
            const GrainContact touched = inputs.contacts(predicted[i], recipe.radius);
            if (touched.touched) {
                predicted[i] = predicted[i] + (touched.normal * std::max(touched.depth, 0.0F));
                if (!contact) {
                    contact = FluidContact{
                        .normal = touched.normal, .depth = 0.0F, .velocity = {}, .body = {}};
                }
            }
        }
        if (const auto way = keep_in(inputs, predicted[i], recipe.radius, flat); way) {
            contact = FluidContact{.normal = *way, .depth = 0.0F, .velocity = {}, .body = {}};
        }
        Vec3f v = (predicted[i] - grains.position[i]) * (1.0F / dt);
        if (grains.phase[i] == GrainPhase::Free && !glued(grains, i)) {
            // Pushing grains out of each other moves them, which would read back as speed: a
            // loose grain squeezed out of a landing pile would fly. It gains at most 20 radii a
            // second over what it had.
            const float most = length(grains.velocity[i]) + (20.0F * recipe.radius);
            const float speed = length(v);
            if (speed > most) {
                v = v * (most / speed);
            }
        }
        if (contact) {
            ++touching;
            const Vec3f relative = v - contact->velocity;
            // How hard it came in: a grain the passes already set on a wall pressed into it with
            // the speed it had before them, so the wall's friction holds it there.
            const float in = dot(relative, contact->normal);
            const float pressed =
                std::min(in, dot(grains.velocity[i] - contact->velocity, contact->normal));
            if (pressed < 0.0F) {
                const Vec3f along = relative - (contact->normal * in);
                const float speed = length(along);
                const float lost = std::min(speed, -pressed * recipe.friction * 2.0F);
                const Vec3f kept = speed > 1e-9F ? along * ((speed - lost) / speed) : Vec3f{};
                // Coming in it bounces back; already leaving it keeps going.
                const Vec3f after =
                    kept + (contact->normal * (in < 0.0F ? -in * recipe.bounce : in));
                if (inputs.host != nullptr && inputs.host->push && contact->body != entt::null) {
                    inputs.host->push(contact->body, (relative - after) * mass, predicted[i], mass);
                }
                v = contact->velocity + after;
            }
        }
        if (flat) {
            v.z = 0.0F;
        }
        grains.velocity[i] = v;
        grains.position[i] = predicted[i];
    }
    grains.contacts = touching;
    grains.work += visits * static_cast<std::size_t>(recipe.iterations);

    strain(recipe, grains, grains.position, inputs, dt, false, report);
}

struct GrainsCacheEntry {
    std::string key;
    std::shared_ptr<const GrainsRecipe> recipe;
};

struct GrainsCache {
    std::mutex mutex;
    std::map<std::string, GrainsCacheEntry, std::less<>> entries;
};
using GrainsCacheHolder = std::shared_ptr<GrainsCache>;

// What a body of grains keeps from tick to tick beside its grains.
struct GrainsBody {
    Grains grains;
    std::uint32_t ticks = 0; // for infection's draws
};

struct GrainsStore {
    std::map<std::string, GrainsBody, std::less<>> bodies;
    std::set<std::string, std::less<>> warned;
    GrainsModelReader models;
    GrainsContactSource contacts;
    GrainsSolver solver;
};
using GrainsStoreHolder = std::shared_ptr<GrainsStore>;

GrainsStore& store_of(World& world) {
    auto& ctx = world.ecs().ctx();
    if (ctx.find<GrainsStoreHolder>() == nullptr) {
        ctx.emplace<GrainsStoreHolder>(std::make_shared<GrainsStore>());
    }
    return *ctx.get<GrainsStoreHolder>();
}

void warn_once(World& world, GrainsStore& store, std::string_view id, const std::string& message) {
    if (store.warned.insert(std::string(id) + "|" + message).second) {
        json::Value data;
        data["error"] = message;
        world.emit("grains_failed", id, std::move(data));
        log::warn("grains can't step", {{"id", std::string(id)}, {"error", message}});
    }
}

// An entity's place in the world: 2D as a turn about z.
Affine3D place_of(World& world, entt::entity entity, bool flat, std::optional<Tree3D>& tree3,
                  std::optional<Tree2D>& tree2) {
    if (flat) {
        if (!tree2) {
            tree2.emplace(world);
        }
        const Transform2D global = tree2->global(entity);
        const Vec2f cs = cos_sin(to_float(global.rotation));
        Affine3D place;
        place.x = Vec3{cs.x, cs.y, 0.0F};
        place.y = Vec3{-cs.y, cs.x, 0.0F};
        place.origin = Vec3{global.position.x, global.position.y, 0.0F};
        return place;
    }
    if (!tree3) {
        tree3.emplace(world);
    }
    return orthonormalized(tree3->global(entity));
}

Vec3f half_size(Vec3 size) {
    return to_float(size) * 0.5F;
}

Vec3f half_size(Vec2 size) {
    return Vec3f{to_float(size.x) * 0.5F, to_float(size.y) * 0.5F, 1.0F};
}

// Grains woken free break off what stays dormant: the glue between them tears.
void break_off(Grains& grains, std::span<const std::uint8_t> woken, GrainPhase to) {
    if (to != GrainPhase::Free) {
        return;
    }
    for (GrainLink& link : grains.links) {
        if (link.broken || woken[link.a] == woken[link.b]) {
            continue;
        }
        if (grains.phase[link.a] == GrainPhase::Dormant ||
            grains.phase[link.b] == GrainPhase::Dormant) {
            link.broken = true;
            grains.wounded[link.a] = 1;
            grains.wounded[link.b] = 1;
        }
    }
}

json::Value point_value(Vec3f p, bool flat) {
    json::Array out;
    out.emplace_back(static_cast<double>(p.x));
    out.emplace_back(static_cast<double>(p.y));
    if (!flat) {
        out.emplace_back(static_cast<double>(p.z));
    }
    return {std::move(out)};
}

void run_body(World& world, GrainsStore& store, entt::entity entity, bool flat, double tick_seconds,
              std::optional<Tree3D>& tree3, std::optional<Tree2D>& tree2,
              const GrainsContacts& contacts) {
    auto& ecs = world.ecs();
    const std::string id(world.id_of(entity));
    if (id.empty()) {
        return;
    }
    std::string recipe_path;
    json::Value overrides;
    bool enabled = true;
    std::string shape_name;
    Vec3f fill_size;
    Vec3f fill_velocity;
    Vec3f bounds_size;
    std::string attach_to;
    std::string model;
    std::vector<Vec3f> polygon;
    if (flat) {
        const auto& body = ecs.get<const Grains2D>(entity);
        for (const Vec2& point : body.polygon) {
            polygon.push_back({to_float(point.x), to_float(point.y), 0.0F});
        }
        recipe_path = body.recipe;
        overrides = body.overrides;
        enabled = body.enabled;
        shape_name = body.shape;
        fill_size = {to_float(body.fill_size.x), to_float(body.fill_size.y), 0.0F};
        fill_velocity = {to_float(body.fill_velocity.x), to_float(body.fill_velocity.y), 0.0F};
        bounds_size = {to_float(body.bounds_size.x), to_float(body.bounds_size.y), 0.0F};
        attach_to = body.attach_to;
    } else {
        const auto& body = ecs.get<const Grains3D>(entity);
        recipe_path = body.recipe;
        overrides = body.overrides;
        enabled = body.enabled;
        shape_name = body.shape;
        fill_size = to_float(body.fill_size);
        fill_velocity = to_float(body.fill_velocity);
        bounds_size = to_float(body.bounds_size);
        attach_to = body.attach_to;
        model = body.model;
    }
    if (!enabled) {
        return;
    }
    auto loaded = load_grains(world, recipe_path, overrides);
    if (!loaded) {
        warn_once(world, store, id, loaded.error().message);
        return;
    }
    const GrainsRecipe& recipe = *loaded.value();
    if (recipe.flat != flat) {
        warn_once(world, store, id,
                  "\"" + recipe_path + "\" is " + (recipe.flat ? "2d" : "3d") +
                      " grains, which a " + (flat ? "Grains2D" : "Grains3D") + " can't step");
        return;
    }
    const Affine3D place = place_of(world, entity, flat, tree3, tree2);
    Affine3D anchor = place;
    if (!attach_to.empty()) {
        const entt::entity holder = world.find(attach_to);
        if (holder == entt::null ||
            !(flat ? ecs.all_of<Transform2D>(holder) : ecs.all_of<Transform3D>(holder))) {
            warn_once(world, store, id,
                      "attach_to \"" + attach_to + "\" is no entity with a " +
                          (flat ? "Transform2D" : "Transform3D"));
            return;
        }
        anchor = place_of(world, holder, flat, tree3, tree2);
    }
    GrainsBody& body = store.bodies[id];
    Grains& grains = body.grains;
    grains.work = 0;
    std::size_t woke = 0;
    if (!grains.filled) {
        if (shape_name == "model" && !flat) {
            if (!store.models) {
                warn_once(world, store, id, "no model reader is set to fill \"" + model + "\"");
                return;
            }
            auto volume = store.models(model);
            if (!volume) {
                warn_once(world, store, id,
                          "shape model \"" + model + "\": " + volume.error().message);
                return;
            }
            fill_grains_volume(recipe, grains, *volume.value(), place, hash_text(id));
        } else if (shape_name == "polygon" && flat) {
            fill_grains_volume(recipe, grains,
                               GrainsVolume{.positions = polygon, .uvs = {}, .indices = {}}, place,
                               hash_text(id));
        } else {
            fill_grains(recipe, grains,
                        shape_name == "sphere" ? GrainsShape::Sphere : GrainsShape::Box, fill_size,
                        place, hash_text(id));
        }
        grains.filled = true;
        if (!attach_to.empty()) {
            const Affine3D to_anchor = anchor.inverse();
            for (std::size_t i = 0; i < grains.size(); ++i) {
                grains.home[i] = apply(to_anchor, grains.position[i]);
            }
        }
        for (Vec3f& v : grains.velocity) {
            v = fill_velocity;
        }
    }
    // Activators wake the grains in their sphere or box.
    const auto activate = [&](entt::entity at, const auto& activator) {
        if (!activator.enabled || (!activator.grains.empty() && activator.grains != id)) {
            return;
        }
        const std::optional<GrainPhase> to = grain_phase_from(activator.phase);
        if (!to) {
            return;
        }
        const Affine3D where = place_of(world, at, flat, tree3, tree2);
        if (activator.shape == "box") {
            woke += wake_grains_box(grains, where, half_size(activator.size), *to, flat);
        } else {
            woke += wake_grains(grains, to_float(where.origin), to_float(activator.radius), *to,
                                activator.push, flat);
        }
    };
    if (flat) {
        for (const auto [e, activator] : ecs.view<const GrainsActivator2D>().each()) {
            if (ecs.all_of<Transform2D>(e)) {
                activate(e, activator);
            }
        }
    } else {
        for (const auto [e, activator] : ecs.view<const GrainsActivator3D>().each()) {
            if (ecs.all_of<Transform3D>(e)) {
                activate(e, activator);
            }
        }
    }
    // Physics fields with particles on push grains as they push particles.
    std::optional<PhysicsFields3D> fields3;
    std::optional<PhysicsFields2D> fields2;
    if (flat && tree2 && !ecs.view<const PhysicsField2D>().empty()) {
        fields2.emplace(world, *tree2);
    } else if (!flat && tree3 && !ecs.view<const PhysicsField3D>().empty()) {
        fields3.emplace(world, *tree3);
    }
    const std::uint32_t seed = hash_text(id);
    const double field_time = static_cast<double>(world.tick()) * tick_seconds;
    GrainsStepInputs inputs;
    inputs.seconds = static_cast<float>(tick_seconds);
    inputs.pool = &world.pool();
    inputs.anchor = anchor;
    if (bounds_size.x > 0.0F && bounds_size.y > 0.0F && (flat || bounds_size.z > 0.0F)) {
        inputs.bounds = place;
        inputs.bounds_half = bounds_size * 0.5F;
    }
    inputs.gravity = flat ? Vec3f{0.0F, 980.0F, 0.0F} : Vec3f{0.0F, -9.8F, 0.0F};
    inputs.host = fluid_host(world, flat);
    if (!flat) {
        inputs.contacts = contacts;
    }
    if (store.solver && !recipe.cpu_only && grains.size() >= kGrainsSolverFrom) {
        inputs.solver = &store.solver;
    }
    if (inputs.host != nullptr && inputs.host->gravity) {
        inputs.gravity = inputs.host->gravity();
    }
    if ((fields2 && !fields2->empty()) || (fields3 && !fields3->empty())) {
        inputs.acceleration = [&](Vec3f p) {
            if (fields2) {
                const Vec2 push = fields2->particle_force(Vec2{p.x, p.y}, seed, field_time);
                return Vec3f{to_float(push.x), to_float(push.y), 0.0F};
            }
            return to_float(fields3->particle_force(Vec3{p.x, p.y, p.z}, seed, field_time));
        };
    }
    // Infection: woken grains wake the dormant ones glued to them.
    if (recipe.infection > 0.0F) {
        const float chance = std::min(1.0F, recipe.infection * inputs.seconds);
        std::vector<std::uint32_t> catching;
        for (std::size_t k = 0; k < grains.links.size(); ++k) {
            const GrainLink& link = grains.links[k];
            // Through glue, or where torn glue's grains still lie near each other.
            if (link.broken &&
                length(grains.position[link.a] - grains.position[link.b]) > link.rest * 1.5F) {
                continue;
            }
            const bool a_awake = grains.phase[link.a] != GrainPhase::Dormant;
            const bool b_awake = grains.phase[link.b] != GrainPhase::Dormant;
            if (a_awake == b_awake) {
                continue;
            }
            const auto draw = mix(seed ^ (body.ticks * 0x9E3779B9U) ^
                                  (static_cast<std::uint32_t>(k) * 0x85EBCA6BU));
            if (unit(draw) < chance) {
                catching.push_back(a_awake ? link.b : link.a);
            }
        }
        for (const std::uint32_t i : catching) {
            if (grains.phase[i] == GrainPhase::Dormant) {
                grains.phase[i] =
                    recipe.start == GrainPhase::Attached ? GrainPhase::Attached : GrainPhase::Free;
                ++woke;
            }
        }
    }
    ++body.ticks;
    const GrainsStepReport report = step_grains(recipe, grains, inputs);
    if (!report.torn.empty()) {
        json::Value data;
        data["count"] = static_cast<std::int64_t>(report.torn.size());
        Vec3f middle;
        for (const Vec3f p : report.torn) {
            middle = middle + p;
        }
        data["at"] = point_value(middle * (1.0F / static_cast<float>(report.torn.size())), flat);
        world.emit("grains_torn", id, std::move(data));
    }
    if (report.detached > 0) {
        json::Value data;
        data["count"] = static_cast<std::int64_t>(report.detached);
        data["at"] = point_value(
            report.detached_middle * (1.0F / static_cast<float>(report.detached)), flat);
        world.emit("grains_detached", id, std::move(data));
    }
    if (woke > 0) {
        json::Value data;
        data["count"] = static_cast<std::int64_t>(woke);
        world.emit("grains_woke", id, std::move(data));
    }
}

void run(World& world, double tick_seconds) {
    auto& ecs = world.ecs();
    if (ecs.view<const Grains3D>().empty() && ecs.view<const Grains2D>().empty()) {
        return;
    }
    GrainsStore& store = store_of(world);
    std::optional<Tree3D> tree3;
    std::optional<Tree2D> tree2;
    std::vector<entt::entity> bodies3;
    for (const auto [entity, body] : ecs.view<const Grains3D>().each()) {
        bodies3.push_back(entity);
    }
    std::vector<entt::entity> bodies2;
    for (const auto [entity, body] : ecs.view<const Grains2D>().each()) {
        bodies2.push_back(entity);
    }
    // The particle colliders 3D grains collide with this tick.
    GrainsContacts contacts;
    if (store.contacts && !bodies3.empty()) {
        contacts = store.contacts(world);
    }
    std::set<std::string, std::less<>> live;
    for (const entt::entity entity : bodies3) {
        live.emplace(world.id_of(entity));
        run_body(world, store, entity, false, tick_seconds, tree3, tree2, contacts);
    }
    for (const entt::entity entity : bodies2) {
        live.emplace(world.id_of(entity));
        run_body(world, store, entity, true, tick_seconds, tree3, tree2, {});
    }
    // Bodies that went take their grains with them.
    std::erase_if(store.bodies, [&](const auto& entry) { return !live.contains(entry.first); });
}

} // namespace

bool is_grains_path(std::string_view path) {
    return path.ends_with(kGrainsSuffix);
}

std::string_view grain_phase_name(GrainPhase phase) {
    switch (phase) {
    case GrainPhase::Dormant:
        return "dormant";
    case GrainPhase::Attached:
        return "attached";
    case GrainPhase::Free:
        break;
    }
    return "free";
}

std::optional<GrainPhase> grain_phase_from(std::string_view name) {
    if (name == "dormant") {
        return GrainPhase::Dormant;
    }
    if (name == "attached") {
        return GrainPhase::Attached;
    }
    if (name == "free") {
        return GrainPhase::Free;
    }
    return std::nullopt;
}

json::Value grains_schema() {
    static const json::Value schema = [] {
        auto parsed = json::parse(kSchema);
        SLASH_ASSERT(parsed.ok(), "the grains schema parses");
        json::Value made = std::move(parsed).value();
        made["properties"]["vfx"] = vfx_hooks_schema();
        return made;
    }();
    return schema;
}

std::vector<json::ValidationError> validate_grains(const json::Value& doc) {
    return json::validate(doc, grains_schema());
}

Result<GrainsRecipe> parse_grains(const json::Value& doc) {
    if (const auto errors = validate_grains(doc); !errors.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          errors.front().path + ": " + errors.front().message);
    }
    GrainsRecipe out;
    if (const json::Value* name = doc.find("name"); name != nullptr) {
        out.name = name->as_string();
    }
    const json::Value* space = doc.find("space");
    out.flat = space != nullptr && space->as_string() == "2d";
    out.radius = number(doc.find("grain_radius"), out.flat ? 4.0F : 0.05F);
    const json::Value* packing = doc.find("packing");
    out.hex = packing != nullptr && packing->as_string() == "hex";
    const json::Value* solver = doc.find("solver");
    out.cpu_only = solver != nullptr && solver->as_string() == "cpu";
    out.density = number(doc.find("density"), out.density);
    out.iterations = static_cast<int>(number(doc.find("iterations"), 4.0F));
    out.substeps = static_cast<int>(number(doc.find("substeps"), 2.0F));
    out.friction = number(doc.find("friction"), out.friction);
    out.bounce = number(doc.find("bounce"), out.bounce);
    out.gravity_scale = number(doc.find("gravity_scale"), out.gravity_scale);
    out.drag = number(doc.find("drag"), out.drag);
    out.max_grains = static_cast<std::size_t>(number(doc.find("max_grains"), 8192.0F));
    if (const json::Value* glue = doc.find("glue"); glue != nullptr) {
        out.glue_reach = number(glue->find("reach"), out.glue_reach);
        out.glue_stiffness = number(glue->find("stiffness"), out.glue_stiffness);
        out.glue_break = number(glue->find("break"), out.glue_break);
        out.plasticity = number(glue->find("plasticity"), out.plasticity);
        out.yield = number(glue->find("yield"), out.yield);
    }
    out.clumping = number(doc.find("clumping"), out.clumping);
    if (const json::Value* attachment = doc.find("attachment"); attachment != nullptr) {
        if (const json::Value* start = attachment->find("start"); start != nullptr) {
            out.start = grain_phase_from(start->as_string()).value_or(GrainPhase::Free);
        }
        out.attach_stiffness = number(attachment->find("stiffness"), out.attach_stiffness);
        out.attach_break = number(attachment->find("break"), out.attach_break);
    }
    out.infection = number(doc.find("infection"), out.infection);
    out.vfx = read_vfx_hooks(doc);
    if (const json::Value* look = doc.find("look"); look != nullptr) {
        out.color = color_of(look->find("color"), out.color);
        out.color_jitter = number(look->find("color_jitter"), out.color_jitter);
        out.wound = color_of(look->find("wound"), out.wound);
        out.wound_mix = number(look->find("wound_mix"), out.wound_mix);
        out.upres = std::clamp(static_cast<int>(number(look->find("upres"), 1.0F)), 1, 8);
        if (const json::Value* strands = look->find("strands"); strands != nullptr) {
            out.strands = strands->as_bool();
        }
        out.strand_width = number(look->find("strand_width"), out.strand_width);
        if (const json::Value* surface = look->find("surface"); surface != nullptr) {
            out.surface = surface->as_bool();
        }
    }
    if (const json::Value* budget = doc.find("budget"); budget != nullptr) {
        out.budget_grains = static_cast<std::size_t>(number(budget->find("grains"), 0.0F));
        out.budget_work = static_cast<std::size_t>(number(budget->find("work"), 0.0F));
    }
    return out;
}

Result<std::shared_ptr<const GrainsRecipe>> load_grains(const World& world, std::string_view path,
                                                        const json::Value& overrides) {
    if (!is_grains_path(path)) {
        return make_error(ErrorCode::InvalidArgument,
                          "\"" + std::string(path) + "\" is not a .grains.json file");
    }
    asset::Assets* assets = asset::assets_of(world.ecs());
    const auto read = [&](std::string_view file) -> Result<std::string> {
        if (assets != nullptr) {
            return assets->read(file, "grains");
        }
        if (world.file_reader()) {
            return world.file_reader()(file);
        }
        return make_error(ErrorCode::PlatformFailure, "the world has no files to read grains from");
    };
    // The chain of files, each over the one it extends.
    std::vector<std::pair<std::string, json::Value>> chain;
    std::string key;
    std::string file(path);
    for (int depth = 0; depth < 8; ++depth) {
        auto text = read(file);
        if (!text) {
            return make_error(text.error().code, file + ": " + text.error().message);
        }
        key += file + "\n" + text.value() + "\n";
        auto doc = json::parse(text.value());
        if (!doc) {
            return make_error(ErrorCode::InvalidArgument, file + ": " + doc.error().message);
        }
        const json::Value* base = doc.value().find("extends");
        std::string next = base != nullptr && base->is_string() ? base->as_string() : "";
        chain.emplace_back(file, std::move(doc).value());
        if (next.empty()) {
            break;
        }
        if (depth == 7) {
            return make_error(ErrorCode::InvalidArgument, file + ": extends goes too deep");
        }
        file = std::move(next);
    }
    if (!overrides.is_null()) {
        key += json::write(overrides, json::Style::Compact);
    }
    GrainsCache* cache = nullptr;
    if (assets != nullptr) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto& ctx = const_cast<World&>(world).ecs().ctx();
        if (ctx.find<GrainsCacheHolder>() == nullptr) {
            ctx.emplace<GrainsCacheHolder>(std::make_shared<GrainsCache>());
        }
        cache = ctx.get<GrainsCacheHolder>().get();
    }
    std::unique_lock<std::mutex> lock;
    const std::string cache_key =
        std::string(path) + "|" +
        (overrides.is_null() ? "" : json::write(overrides, json::Style::Compact));
    if (cache != nullptr) {
        lock = std::unique_lock<std::mutex>(cache->mutex);
        if (const auto found = cache->entries.find(cache_key);
            found != cache->entries.end() && found->second.key == key) {
            return found->second.recipe;
        }
    }
    json::Value merged = chain.back().second;
    for (std::size_t i = chain.size() - 1; i-- > 0;) {
        merged = merge_patch(merged, chain[i].second);
    }
    if (!overrides.is_null()) {
        merged = merge_patch(merged, overrides);
    }
    if (json::Object* object = merged.is_object() ? &merged.as_object() : nullptr;
        object != nullptr) {
        object->erase("extends");
    }
    auto recipe = parse_grains(merged);
    if (!recipe) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(path) + ": " + recipe.error().message);
    }
    auto made = std::make_shared<const GrainsRecipe>(std::move(recipe).value());
    if (cache != nullptr) {
        cache->entries[cache_key] = GrainsCacheEntry{.key = std::move(key), .recipe = made};
    }
    return made;
}

void Grains::add(Vec3f p, Vec3f home_point, GrainPhase phase_at_start, float shade_value,
                 Vec2f uv_value) {
    position.push_back(p);
    velocity.emplace_back();
    home.push_back(home_point);
    phase.push_back(phase_at_start);
    shade.push_back(shade_value);
    wounded.push_back(0);
    uv.push_back(uv_value);
}

void Grains::glue(float reach, bool flat) {
    links.clear();
    if (reach > 0.0F && !position.empty()) {
        NeighborIndex index;
        index.build(position, reach, flat);
        const float reach2 = reach * reach;
        for (std::size_t i = 0; i < position.size(); ++i) {
            index.around(position[i], [&](std::uint32_t j) {
                if (j <= i) {
                    return;
                }
                const Vec3f d = position[i] - position[j];
                const float d2 = dot(d, d);
                if (d2 < reach2) {
                    links.push_back(GrainLink{.a = static_cast<std::uint32_t>(i),
                                              .b = j,
                                              .rest = std::sqrt(d2),
                                              .broken = false});
                }
            });
        }
    }
    index_links();
}

void Grains::index_links() {
    const std::size_t n = position.size();
    link_start.assign(n + 1, 0);
    for (const GrainLink& link : links) {
        ++link_start[link.a + 1];
        ++link_start[link.b + 1];
    }
    for (std::size_t i = 0; i < n; ++i) {
        link_start[i + 1] += link_start[i];
    }
    links_of.assign(links.size() * 2, 0);
    std::vector<std::uint32_t> next(link_start.begin(), link_start.end() - 1);
    for (std::size_t k = 0; k < links.size(); ++k) {
        links_of[next[links[k].a]++] = static_cast<std::uint32_t>(k);
        links_of[next[links[k].b]++] = static_cast<std::uint32_t>(k);
    }
}

std::size_t Grains::intact_links() const {
    return static_cast<std::size_t>(
        std::ranges::count_if(links, [](const GrainLink& link) { return !link.broken; }));
}

std::size_t Grains::count(GrainPhase phase_of) const {
    return static_cast<std::size_t>(std::ranges::count(phase, phase_of));
}

namespace {

// Packs grains by the recipe over the box from low to high in place's space, where inside says,
// giving each the texture coordinates uv_at says (none when empty).
void fill_lattice(const GrainsRecipe& recipe, Grains& grains, Vec3f low, Vec3f high,
                  const std::function<bool(Vec3f)>& inside, const Affine3D& place,
                  std::uint32_t seed, const std::function<Vec2f(Vec3f)>& uv_at = {}) {
    const bool flat = recipe.flat;
    const float spacing = 2.0F * recipe.radius;
    const std::size_t limit = std::min(recipe.max_grains, kMaxGrains);
    const Vec3f size = high - low;
    // Hex rows sit closer: sqrt(3)/2 of a spacing apart.
    const float row = recipe.hex ? spacing * 0.8660254F : spacing;
    const auto count = [](float extent, float step) {
        return extent > 0.0F ? static_cast<int>(std::floor(extent / step)) : 0;
    };
    const int nx = count(size.x, spacing);
    const int ny = count(size.y, row);
    const int nz = flat ? 1 : count(size.z, row);
    for (int k = 0; k < nz; ++k) {
        for (int j = 0; j < ny; ++j) {
            const bool shifted = recipe.hex && ((j + k) % 2) == 1;
            for (int i = 0; i < nx && grains.size() < limit; ++i) {
                const float shift = shifted ? recipe.radius : 0.0F;
                const Vec3f local{low.x + ((static_cast<float>(i) + 0.5F) * spacing) + shift,
                                  low.y + ((static_cast<float>(j) + 0.5F) * row),
                                  flat ? 0.0F : low.z + ((static_cast<float>(k) + 0.5F) * row)};
                if (local.x + recipe.radius > high.x + 1e-6F || !inside(local)) {
                    continue;
                }
                // A hundredth of a spacing's jitter, so stacks aren't balanced on a pin.
                const auto index = static_cast<std::uint32_t>(grains.size());
                const std::uint32_t h = seed ^ (index * 0x27D4EB2FU);
                const float jitter = spacing * 0.01F;
                const Vec3f shaken{local.x + ((unit(h ^ 1U) - 0.5F) * jitter),
                                   local.y + ((unit(h ^ 2U) - 0.5F) * jitter),
                                   flat ? 0.0F : local.z + ((unit(h ^ 3U) - 0.5F) * jitter)};
                Vec3f at = apply(place, shaken);
                if (flat) {
                    at.z = 0.0F;
                }
                const float shade = (unit(seed ^ (index * 0x85EBCA6BU)) * 2.0F) - 1.0F;
                grains.add(at, shaken, recipe.start, shade, uv_at ? uv_at(shaken) : Vec2f{});
            }
        }
    }
    grains.glue(recipe.glue_reach * spacing * 1.05F, flat);
}

// The x of each place a line along x at (y, z) crosses a triangle, nearest first. The line is
// nudged by a hair so it never runs exactly along an edge.
std::vector<float> crossings(const GrainsVolume& volume, float y, float z) {
    std::vector<float> out;
    y += 1.37e-5F;
    z += 2.71e-5F;
    for (std::size_t t = 0; t + 2 < volume.indices.size(); t += 3) {
        const Vec3f a = volume.positions[volume.indices[t]];
        const Vec3f b = volume.positions[volume.indices[t + 1]];
        const Vec3f c = volume.positions[volume.indices[t + 2]];
        // Barycentric coordinates of (y, z) in the triangle seen down x.
        const float d = ((b.y - a.y) * (c.z - a.z)) - ((c.y - a.y) * (b.z - a.z));
        if (std::abs(d) < 1e-12F) {
            continue;
        }
        const float u = (((y - a.y) * (c.z - a.z)) - ((c.y - a.y) * (z - a.z))) / d;
        const float v = (((b.y - a.y) * (z - a.z)) - ((y - a.y) * (b.z - a.z))) / d;
        if (u < 0.0F || v < 0.0F || u + v > 1.0F) {
            continue;
        }
        out.push_back(a.x + ((b.x - a.x) * u) + ((c.x - a.x) * v));
    }
    std::ranges::sort(out);
    return out;
}

// The point of triangle abc nearest p, as weights of a, b and c.
std::array<float, 3> nearest_on_triangle(Vec3f p, Vec3f a, Vec3f b, Vec3f c) {
    const Vec3f ab = b - a;
    const Vec3f ac = c - a;
    const Vec3f ap = p - a;
    const float d1 = dot(ab, ap);
    const float d2 = dot(ac, ap);
    if (d1 <= 0.0F && d2 <= 0.0F) {
        return {1.0F, 0.0F, 0.0F};
    }
    const Vec3f bp = p - b;
    const float d3 = dot(ab, bp);
    const float d4 = dot(ac, bp);
    if (d3 >= 0.0F && d4 <= d3) {
        return {0.0F, 1.0F, 0.0F};
    }
    const float vc = (d1 * d4) - (d3 * d2);
    if (vc <= 0.0F && d1 >= 0.0F && d3 <= 0.0F) {
        const float v = d1 / (d1 - d3);
        return {1.0F - v, v, 0.0F};
    }
    const Vec3f cp = p - c;
    const float d5 = dot(ab, cp);
    const float d6 = dot(ac, cp);
    if (d6 >= 0.0F && d5 <= d6) {
        return {0.0F, 0.0F, 1.0F};
    }
    const float vb = (d5 * d2) - (d1 * d6);
    if (vb <= 0.0F && d2 >= 0.0F && d6 <= 0.0F) {
        const float w = d2 / (d2 - d6);
        return {1.0F - w, 0.0F, w};
    }
    const float va = (d3 * d6) - (d5 * d4);
    if (va <= 0.0F && (d4 - d3) >= 0.0F && (d5 - d6) >= 0.0F) {
        const float w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return {0.0F, 1.0F - w, w};
    }
    const float denom = 1.0F / (va + vb + vc);
    const float v = vb * denom;
    const float w = vc * denom;
    return {1.0F - v - w, v, w};
}

// Finds a mesh's triangles near a point: each triangle listed in the cells of a grid its box
// touches.
class TriangleGrid {
public:
    TriangleGrid(const GrainsVolume& volume, Vec3f low, Vec3f high, float cell)
        : volume_(volume), low_(low), cell_(cell) {
        const auto cells = [&](float extent) {
            return std::max(1, static_cast<int>(std::ceil(extent / cell)) + 1);
        };
        n_ = {cells(high.x - low.x), cells(high.y - low.y), cells(high.z - low.z)};
        start_.assign((static_cast<std::size_t>(n_[0]) * static_cast<std::size_t>(n_[1]) *
                       static_cast<std::size_t>(n_[2])) +
                          1,
                      0);
        // Two passes: count, then place.
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<std::uint32_t> next;
            if (pass == 1) {
                for (std::size_t c = 1; c < start_.size(); ++c) {
                    start_[c] += start_[c - 1];
                }
                triangles_.assign(start_.back(), 0);
                next.assign(start_.begin(), start_.end() - 1);
            }
            for (std::size_t t = 0; t + 2 < volume.indices.size(); t += 3) {
                const Vec3f a = volume.positions[volume.indices[t]];
                const Vec3f b = volume.positions[volume.indices[t + 1]];
                const Vec3f c = volume.positions[volume.indices[t + 2]];
                const std::array<int, 3> lo =
                    at({std::min({a.x, b.x, c.x}), std::min({a.y, b.y, c.y}),
                        std::min({a.z, b.z, c.z})});
                const std::array<int, 3> hi =
                    at({std::max({a.x, b.x, c.x}), std::max({a.y, b.y, c.y}),
                        std::max({a.z, b.z, c.z})});
                for (int z = lo[2]; z <= hi[2]; ++z) {
                    for (int y = lo[1]; y <= hi[1]; ++y) {
                        for (int x = lo[0]; x <= hi[0]; ++x) {
                            const std::size_t c_at = flat_index(x, y, z);
                            if (pass == 0) {
                                ++start_[c_at + 1];
                            } else {
                                triangles_[next[c_at]++] = static_cast<std::uint32_t>(t);
                            }
                        }
                    }
                }
            }
        }
    }

    // The texture coordinates of the surface point nearest p: the triangles in p's cell and the
    // rings of cells round it, out until a ring past the first that holds any.
    [[nodiscard]] Vec2f uv_near(Vec3f p) const {
        const std::array<int, 3> middle = at(p);
        float best = 3.0e38F;
        Vec2f out;
        int found_at = -1;
        const int most = std::max({n_[0], n_[1], n_[2]});
        for (int ring = 0; ring <= most && (found_at < 0 || ring <= found_at + 1); ++ring) {
            for (int z = middle[2] - ring; z <= middle[2] + ring; ++z) {
                for (int y = middle[1] - ring; y <= middle[1] + ring; ++y) {
                    for (int x = middle[0] - ring; x <= middle[0] + ring; ++x) {
                        const bool shell = std::abs(x - middle[0]) == ring ||
                                           std::abs(y - middle[1]) == ring ||
                                           std::abs(z - middle[2]) == ring;
                        if (!shell || x < 0 || y < 0 || z < 0 || x >= n_[0] || y >= n_[1] ||
                            z >= n_[2]) {
                            continue;
                        }
                        const std::size_t c = flat_index(x, y, z);
                        for (std::uint32_t k = start_[c]; k < start_[c + 1]; ++k) {
                            const std::uint32_t t = triangles_[k];
                            const std::uint32_t ia = volume_.indices[t];
                            const std::uint32_t ib = volume_.indices[t + 1];
                            const std::uint32_t ic = volume_.indices[t + 2];
                            const Vec3f a = volume_.positions[ia];
                            const Vec3f b = volume_.positions[ib];
                            const Vec3f cc = volume_.positions[ic];
                            const std::array<float, 3> w = nearest_on_triangle(p, a, b, cc);
                            const Vec3f q = (a * w[0]) + (b * w[1]) + (cc * w[2]);
                            const Vec3f d = q - p;
                            const float d2 = dot(d, d);
                            if (d2 < best) {
                                best = d2;
                                found_at = found_at < 0 ? ring : found_at;
                                const Vec2f ua = volume_.uvs[ia];
                                const Vec2f ub = volume_.uvs[ib];
                                const Vec2f uc = volume_.uvs[ic];
                                out = {(ua.x * w[0]) + (ub.x * w[1]) + (uc.x * w[2]),
                                       (ua.y * w[0]) + (ub.y * w[1]) + (uc.y * w[2])};
                            }
                        }
                    }
                }
            }
        }
        return out;
    }

private:
    [[nodiscard]] std::array<int, 3> at(Vec3f p) const {
        const auto one = [&](float v, float from, int n) {
            return std::clamp(static_cast<int>(std::floor((v - from) / cell_)), 0, n - 1);
        };
        return {one(p.x, low_.x, n_[0]), one(p.y, low_.y, n_[1]), one(p.z, low_.z, n_[2])};
    }
    [[nodiscard]] std::size_t flat_index(int x, int y, int z) const {
        const auto size = [](int v) { return static_cast<std::size_t>(v); };
        return (((size(z) * size(n_[1])) + size(y)) * size(n_[0])) + size(x);
    }

    const GrainsVolume& volume_;
    Vec3f low_;
    float cell_;
    std::array<int, 3> n_{};
    std::vector<std::uint32_t> start_;
    std::vector<std::uint32_t> triangles_;
};

} // namespace

void fill_grains(const GrainsRecipe& recipe, Grains& grains, GrainsShape shape, Vec3f size,
                 const Affine3D& place, std::uint32_t seed) {
    if (shape == GrainsShape::Sphere) {
        size = {size.x, size.x, recipe.flat ? 0.0F : size.x};
    }
    const float r2 = (size.x * 0.5F) * (size.x * 0.5F);
    fill_lattice(
        recipe, grains, size * -0.5F, size * 0.5F,
        [&](Vec3f local) { return shape != GrainsShape::Sphere || dot(local, local) <= r2; }, place,
        seed);
}

void fill_grains_volume(const GrainsRecipe& recipe, Grains& grains, const GrainsVolume& volume,
                        const Affine3D& place, std::uint32_t seed) {
    if (volume.positions.empty()) {
        return;
    }
    Vec3f low = volume.positions.front();
    Vec3f high = low;
    for (const Vec3f& p : volume.positions) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    if (recipe.flat) {
        // An outline: even-odd along x.
        const std::vector<Vec3f>& outline = volume.positions;
        fill_lattice(
            recipe, grains, {low.x, low.y, 0.0F}, {high.x, high.y, 0.0F},
            [&](Vec3f local) {
                bool inside = false;
                const float y = local.y + 1.37e-5F;
                for (std::size_t i = 0, j = outline.size() - 1; i < outline.size(); j = i++) {
                    const Vec3f a = outline[i];
                    const Vec3f b = outline[j];
                    if ((a.y > y) != (b.y > y) &&
                        local.x < a.x + ((b.x - a.x) * (y - a.y) / (b.y - a.y))) {
                        inside = !inside;
                    }
                }
                return inside;
            },
            place, seed);
        return;
    }
    // Each row's crossings, worked out once for its grains.
    float row_y = 3.0e38F;
    float row_z = 3.0e38F;
    std::vector<float> row;
    const auto inside = [&](Vec3f local) {
        if (local.y != row_y || local.z != row_z) {
            row_y = local.y;
            row_z = local.z;
            row = crossings(volume, local.y, local.z);
        }
        const auto before = std::ranges::upper_bound(row, local.x) - row.begin();
        return (before % 2) == 1;
    };
    std::optional<TriangleGrid> grid;
    if (volume.uvs.size() == volume.positions.size()) {
        grid.emplace(volume, low, high, std::max(recipe.radius * 4.0F, 1e-4F));
    }
    fill_lattice(
        recipe, grains, low, high, inside, place, seed,
        grid ? std::function<Vec2f(Vec3f)>([&grid](Vec3f local) { return grid->uv_near(local); })
             : std::function<Vec2f(Vec3f)>());
}

void set_grains_model_reader(World& world, GrainsModelReader reader) {
    store_of(world).models = std::move(reader);
}

Result<std::shared_ptr<const GrainsVolume>> read_grains_model(const World& world,
                                                              const std::string& path) {
    const auto* holder = world.ecs().ctx().find<GrainsStoreHolder>();
    if (holder == nullptr || !(*holder)->models) {
        return make_error(ErrorCode::NotFound, "no model reader is set to fill \"" + path + "\"");
    }
    return (*holder)->models(path);
}

void set_grains_contact_source(World& world, GrainsContactSource source) {
    store_of(world).contacts = std::move(source);
}

void set_grains_solver(World& world, GrainsSolver solver) {
    store_of(world).solver = std::move(solver);
}

float grain_mass(const GrainsRecipe& recipe) {
    const float spacing = 2.0F * recipe.radius;
    // 2D is in pixels at 100 a meter, a meter deep.
    return recipe.flat ? recipe.density * spacing * spacing * 0.0001F
                       : recipe.density * spacing * spacing * spacing;
}

GrainsStepReport step_grains(const GrainsRecipe& recipe, Grains& grains,
                             const GrainsStepInputs& inputs) {
    GrainsStepReport report;
    const int steps = std::max(recipe.substeps, 1);
    const float dt = inputs.seconds / static_cast<float>(steps);
    if (dt <= 0.0F || grains.size() == 0) {
        return report;
    }
    if (grains.link_start.size() != grains.size() + 1) {
        grains.index_links();
    }
    for (int s = 0; s < steps; ++s) {
        substep(recipe, grains, inputs, dt, report);
    }
    // A grain that went wrong goes back to its place.
    for (std::size_t i = 0; i < grains.size(); ++i) {
        const Vec3f p = grains.position[i];
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            grains.position[i] = apply(inputs.anchor, grains.home[i]);
            grains.velocity[i] = {};
        }
    }
    return report;
}

std::size_t wake_grains(Grains& grains, Vec3f center, float radius, GrainPhase to, float push,
                        bool flat) {
    std::size_t woke = 0;
    if (flat) {
        center.z = 0.0F;
    }
    const float r2 = radius * radius;
    std::vector<std::uint8_t> woken(grains.size(), 0);
    for (std::size_t i = 0; i < grains.size(); ++i) {
        const Vec3f away = grains.position[i] - center;
        const float d2 = dot(away, away);
        if (d2 > r2 || grains.phase[i] >= to) {
            continue;
        }
        grains.phase[i] = to;
        woken[i] = 1;
        ++woke;
        if (push > 0.0F && d2 > 1e-12F) {
            grains.velocity[i] = grains.velocity[i] + (away * (push / std::sqrt(d2)));
        }
    }
    break_off(grains, woken, to);
    return woke;
}

std::size_t wake_grains_box(Grains& grains, const Affine3D& place, Vec3f half, GrainPhase to,
                            bool flat) {
    std::size_t woke = 0;
    std::vector<std::uint8_t> woken(grains.size(), 0);
    const Affine3D to_local = place.inverse();
    for (std::size_t i = 0; i < grains.size(); ++i) {
        const Vec3f local = apply(to_local, grains.position[i]);
        if (std::abs(local.x) > half.x || std::abs(local.y) > half.y ||
            (!flat && std::abs(local.z) > half.z) || grains.phase[i] >= to) {
            continue;
        }
        grains.phase[i] = to;
        woken[i] = 1;
        ++woke;
    }
    break_off(grains, woken, to);
    return woke;
}

Vec4 grain_color(const GrainsRecipe& recipe, const Grains& grains, std::size_t i) {
    const float shade = 1.0F + (grains.shade[i] * recipe.color_jitter);
    Vec4 c{recipe.color.x * shade, recipe.color.y * shade, recipe.color.z * shade, recipe.color.w};
    if (grains.wounded[i] != 0 && recipe.wound_mix > 0.0F) {
        const float t = recipe.wound_mix;
        c = Vec4{c.x + ((recipe.wound.x - c.x) * t), c.y + ((recipe.wound.y - c.y) * t),
                 c.z + ((recipe.wound.z - c.z) * t), c.w + ((recipe.wound.w - c.w) * t)};
    }
    return Vec4{std::clamp(c.x, 0.0F, 1.0F), std::clamp(c.y, 0.0F, 1.0F),
                std::clamp(c.z, 0.0F, 1.0F), std::clamp(c.w, 0.0F, 1.0F)};
}

void grain_draw_points(const GrainsRecipe& recipe, const Grains& grains,
                       std::vector<GrainDrawPoint>& points) {
    points.clear();
    const int upres = std::clamp(recipe.upres, 1, 8);
    const auto n = static_cast<float>(upres);
    // A touch wider than the grain so a packed body reads as solid.
    const float width = recipe.radius * 2.3F;
    const float size = width / (recipe.flat ? std::sqrt(n) : std::cbrt(n));
    points.reserve(grains.size() * static_cast<std::size_t>(upres));
    const bool indexed = grains.link_start.size() == grains.size() + 1;
    for (std::size_t i = 0; i < grains.size(); ++i) {
        const auto grain = static_cast<std::uint32_t>(i);
        const Vec3f p = grains.position[i];
        points.push_back({.position = p, .size = size, .grain = grain});
        if (upres == 1) {
            continue;
        }
        // The links still holding, to grains not pulled far away.
        std::array<std::uint32_t, 32> near{};
        std::size_t count = 0;
        if (indexed) {
            for (std::uint32_t k = grains.link_start[i]; k < grains.link_start[i + 1]; ++k) {
                const GrainLink& link = grains.links[grains.links_of[k]];
                const std::uint32_t other = link.a == grain ? link.b : link.a;
                const Vec3f d = grains.position[other] - p;
                if (!link.broken && dot(d, d) < (link.rest * link.rest * 4.0F) &&
                    count < near.size()) {
                    near[count++] = other;
                }
            }
        }
        for (int c = 1; c < upres; ++c) {
            const std::uint32_t h = mix((grain * 0x9E3779B9U) ^ static_cast<std::uint32_t>(c));
            const Vec3f shake{(unit(h ^ 1U) - 0.5F) * recipe.radius * 0.3F,
                              (unit(h ^ 2U) - 0.5F) * recipe.radius * 0.3F,
                              recipe.flat ? 0.0F : (unit(h ^ 3U) - 0.5F) * recipe.radius * 0.3F};
            Vec3f at;
            if (count > 0) {
                // Toward a glued neighbor, no farther than a third of the way: the neighbor
                // fills its own side.
                const auto which = static_cast<std::size_t>(c - 1);
                const std::size_t pass = which / count; // the second time round, half as far
                const float t = 0.35F / static_cast<float>(pass + 1);
                at = p + ((grains.position[near[which % count]] - p) * t) + shake;
            } else {
                // A loose grain's points lie round it.
                Vec3f out{unit(h ^ 4U) - 0.5F, unit(h ^ 5U) - 0.5F,
                          recipe.flat ? 0.0F : unit(h ^ 6U) - 0.5F};
                const float len = std::sqrt(dot(out, out));
                out = len > 1e-6F ? out * (recipe.radius * 0.5F / len) : Vec3f{};
                at = p + out;
            }
            points.push_back({.position = at, .size = size, .grain = grain});
        }
    }
}

void grain_strands(const GrainsRecipe& recipe, const Grains& grains,
                   std::vector<GrainStrand>& strands) {
    strands.clear();
    if (!recipe.strands) {
        return;
    }
    const float touching = recipe.radius * 2.2F;
    const float width = recipe.radius * 2.0F * recipe.strand_width;
    for (const GrainLink& link : grains.links) {
        if (link.broken || (grains.phase[link.a] == GrainPhase::Dormant &&
                            grains.phase[link.b] == GrainPhase::Dormant)) {
            continue;
        }
        // Stretched past its rest and its grains apart.
        const Vec3f d = grains.position[link.b] - grains.position[link.a];
        const float reach = std::max(touching, link.rest * 1.1F);
        if (dot(d, d) <= reach * reach) {
            continue;
        }
        strands.push_back({.a = grains.position[link.a],
                           .b = grains.position[link.b],
                           .width = width,
                           .grain = link.a});
    }
}

const Grains* grains_of(const World& world, entt::entity entity) {
    const auto* holder = world.ecs().ctx().find<GrainsStoreHolder>();
    if (holder == nullptr || !world.valid(entity)) {
        return nullptr;
    }
    const auto found = (*holder)->bodies.find(world.id_of(entity));
    return found != (*holder)->bodies.end() ? &found->second.grains : nullptr;
}

Grains* grains_of_mut(World& world, entt::entity entity) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    return const_cast<Grains*>(grains_of(world, entity));
}

std::vector<std::pair<entt::entity, std::size_t>>
wake_grains_area(World& world, Vec3 at, float radius, bool flat, float push) {
    std::vector<entt::entity> bodies;
    if (flat) {
        for (const entt::entity entity : world.ecs().view<const Grains2D>()) {
            bodies.push_back(entity);
        }
    } else {
        for (const entt::entity entity : world.ecs().view<const Grains3D>()) {
            bodies.push_back(entity);
        }
    }
    std::ranges::sort(bodies, {}, [](entt::entity e) { return entt::to_entity(e); });
    std::vector<std::pair<entt::entity, std::size_t>> out;
    for (const entt::entity entity : bodies) {
        Grains* grains = grains_of_mut(world, entity);
        if (grains == nullptr) {
            continue;
        }
        const std::size_t woke =
            wake_grains(*grains, to_float(at), radius, GrainPhase::Free, push, flat);
        if (woke > 0) {
            json::Value data;
            data["count"] = static_cast<std::int64_t>(woke);
            data["at"] = point_value(to_float(at), flat);
            world.emit("grains_woke", world.id_of(entity), std::move(data));
            out.emplace_back(entity, woke);
        }
    }
    return out;
}

void install_grains(World& world) {
    if (world.ecs().ctx().find<GrainsStoreHolder>() != nullptr) {
        return;
    }
    store_of(world);
    world.add_reset([](World& w) {
        if (auto* holder = w.ecs().ctx().find<GrainsStoreHolder>(); holder != nullptr) {
            (*holder)->bodies.clear();
            (*holder)->warned.clear();
        }
    });
    world.add_memory_source("grains", [](const World& w) {
        MemoryPart part;
        part.name = "grains";
        std::uint64_t bytes = 0;
        std::uint64_t count = 0;
        if (const auto* holder = w.ecs().ctx().find<GrainsStoreHolder>(); holder != nullptr) {
            for (const auto& [id, body] : (*holder)->bodies) {
                const Grains& g = body.grains;
                bytes +=
                    (g.position.capacity() + g.velocity.capacity() + g.home.capacity()) *
                        sizeof(Vec3f) +
                    g.phase.capacity() + (g.shade.capacity() * sizeof(float)) +
                    g.wounded.capacity() + (g.uv.capacity() * sizeof(Vec2f)) +
                    (g.links.capacity() * sizeof(GrainLink)) +
                    ((g.link_start.capacity() + g.links_of.capacity()) * sizeof(std::uint32_t));
                count += g.size();
            }
            part.counts["bodies"] = (*holder)->bodies.size();
        }
        part.bytes = bytes;
        part.counts["grains"] = count;
        return part;
    });
    world.add_system("grains", run,
                     {.doc = "Fills, wakes and steps each Grains3D and Grains2D: glued grains "
                             "that touch with friction, tear, dent and clump.",
                      .priority = 958});
}

} // namespace slash::world
