#include "slash/animation/motion_matching.hpp"

#include "slash/asset/assets.hpp"
#include "slash/core/text.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <string>
#include <utility>

namespace slash::animation {

namespace {

using scene3d::Model;
using scene3d::ModelAnimation;
using scene3d::NodePose;
using scene3d::NodeProperty;

// How near, in seconds, the best match must be to where the playing animation is for it to play
// on instead of blending to it.
constexpr double kSameFrame = 0.2;
// The most whole loops of an animation its root is followed through.
constexpr int kMaxLoops = 64;

std::string did_you_mean(const Model& model, const std::string& name) {
    std::vector<std::string> names;
    names.reserve(model.nodes.size());
    for (const auto& node : model.nodes) {
        names.push_back(node.name);
    }
    const std::string_view close = closest_match(name, names);
    return close.empty() ? "" : " (did you mean \"" + std::string(close) + "\"?)";
}

// The root's transform in its parent at a time from 0 to the animation's length.
world::Affine3D root_local(const Model& model, const ModelAnimation& animation, int root,
                           double time) {
    const auto& node = model.nodes[static_cast<std::size_t>(root)];
    NodePose pose{.position = node.position, .rotation = node.rotation, .scale = node.scale};
    for (const scene3d::NodeTrack& track : animation.tracks) {
        if (track.node != static_cast<std::size_t>(root)) {
            continue;
        }
        const auto v = scene3d::sample_track(track, time, animation.length, animation.loop);
        switch (track.property) {
        case NodeProperty::Position:
            pose.position = {v[0], v[1], v[2]};
            break;
        case NodeProperty::Rotation:
            pose.rotation = scene3d::normalized(Quat{v[0], v[1], v[2], v[3]});
            break;
        case NodeProperty::Scale:
            pose.scale = {v[0], v[1], v[2]};
            break;
        }
    }
    return scene3d::node_transform(pose);
}

// The root's transform at any time: past a looping animation's end it goes on from where the
// loop left it, and an animation that doesn't loop holds its ends.
world::Affine3D root_at(const Model& model, const ModelAnimation& animation, int root,
                        double time) {
    const double length = animation.length;
    if (!animation.loop || !(length > 0.0)) {
        return root_local(model, animation, root, std::clamp(time, 0.0, std::max(length, 0.0)));
    }
    const double loops = std::clamp(std::floor(time / length), 0.0, double{kMaxLoops});
    const double within = std::clamp(time - (loops * length), 0.0, length);
    const world::Affine3D cycle = root_local(model, animation, root, length) *
                                  root_local(model, animation, root, 0.0).inverse();
    world::Affine3D out = root_local(model, animation, root, within);
    for (int i = 0; i < static_cast<int>(loops); ++i) {
        out = cycle * out;
    }
    return out;
}

// Time wrapped into a looping animation, or clamped to one that doesn't loop.
double wrapped(const ModelAnimation& animation, double time) {
    if (!(animation.length > 0.0)) {
        return 0.0;
    }
    if (animation.loop) {
        const double t = std::fmod(time, animation.length);
        return t < 0.0 ? t + animation.length : t;
    }
    return std::clamp(time, 0.0, animation.length);
}

// The bones' places in the root's space at a time.
std::vector<Vec3> bone_places(const MotionDatabase& database, const Model& model,
                              const ModelAnimation& animation, double time) {
    std::vector<NodePose> pose = scene3d::rest_pose(model);
    scene3d::blend_animation(model, model, animation, wrapped(animation, time), 1.0F, {}, pose);
    const auto globals = scene3d::node_globals(model, pose);
    const world::Affine3D into_root = globals[static_cast<std::size_t>(database.root)].inverse();
    std::vector<Vec3> out;
    out.reserve(database.bones.size());
    for (const int bone : database.bones) {
        out.push_back(into_root.apply(globals[static_cast<std::size_t>(bone)].origin));
    }
    return out;
}

Vec3 flat(Vec3 v) {
    return {v.x, real_t{0}, v.z};
}

Vec3 unit(Vec3 v) {
    const real_t length = std::sqrt((v.x * v.x) + (v.y * v.y) + (v.z * v.z));
    return length > real_t{1e-6F} ? v * (real_t{1} / length) : Vec3{};
}

// A rotation's turn as a quaternion, its scale left out.
Quat turn_of(const world::Affine3D& transform) {
    return scene3d::decompose(transform).rotation;
}

Vec3 rotate(const Quat& q, Vec3 v) {
    return world::rotation_basis(q).basis(v);
}

} // namespace

Result<MotionDatabase> build_motion_database(const Model& model, const MotionSettings& settings) {
    MotionDatabase out;
    out.root = scene3d::find_node(model, settings.root);
    if (settings.root.empty()) {
        return make_error(ErrorCode::InvalidArgument, "no root: name the node that carries the "
                                                      "motion");
    }
    if (out.root < 0) {
        return make_error(ErrorCode::InvalidArgument, "the model has no node \"" + settings.root +
                                                          "\"" +
                                                          did_you_mean(model, settings.root));
    }
    for (const std::string& bone : settings.bones) {
        const int node = scene3d::find_node(model, bone);
        if (node < 0) {
            return make_error(ErrorCode::InvalidArgument,
                              "the model has no node \"" + bone + "\"" + did_you_mean(model, bone));
        }
        out.bones.push_back(node);
    }
    for (const float time : settings.trajectory_times) {
        if (!std::isfinite(time) || time <= 0.0F) {
            return make_error(ErrorCode::InvalidArgument,
                              "trajectory times are seconds ahead, above 0");
        }
    }
    out.trajectory_times = settings.trajectory_times;
    if (settings.animations.empty()) {
        for (std::size_t i = 0; i < model.animations.size(); ++i) {
            out.animations.push_back(model.animations[i].name);
            out.model_animations.push_back(i);
        }
    } else {
        for (const std::string& name : settings.animations) {
            const auto found = std::ranges::find(model.animations, name, &ModelAnimation::name);
            if (found == model.animations.end()) {
                std::vector<std::string> names;
                names.reserve(model.animations.size());
                for (const auto& animation : model.animations) {
                    names.push_back(animation.name);
                }
                const std::string_view close = closest_match(name, names);
                return make_error(
                    ErrorCode::InvalidArgument,
                    "the model has no animation \"" + name + "\"" +
                        (close.empty() ? "" : " (did you mean \"" + std::string(close) + "\"?)"));
            }
            out.animations.push_back(name);
            out.model_animations.push_back(
                static_cast<std::size_t>(found - model.animations.begin()));
        }
    }
    out.root_rest =
        scene3d::node_globals(model, scene3d::rest_pose(model))[static_cast<std::size_t>(out.root)];
    out.pose_dimensions = out.bones.size() * 6;
    out.dimensions = out.pose_dimensions + (out.trajectory_times.size() * 4);
    if (out.dimensions == 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "nothing to match: name bones or trajectory times");
    }

    const float frame_rate = std::isfinite(settings.frame_rate) && settings.frame_rate > 0.0F
                                 ? settings.frame_rate
                                 : 30.0F;
    const double step = 1.0 / static_cast<double>(frame_rate);
    const double ahead = out.trajectory_times.empty()
                             ? 0.0
                             : static_cast<double>(*std::ranges::max_element(out.trajectory_times));
    std::vector<float> raw;
    for (std::size_t a = 0; a < out.animations.size(); ++a) {
        const ModelAnimation& animation = model.animations[out.model_animations[a]];
        // A looping animation's last frame is its first; one that doesn't loop needs its path.
        const double last = animation.loop ? animation.length - (step * 0.5)
                                           : animation.length - ahead + (step * 0.01);
        const auto steps =
            last >= 0.0 ? static_cast<std::size_t>(std::floor(last / step)) + 1 : std::size_t{0};
        for (std::size_t i = 0; i < steps; ++i) {
            const double time = static_cast<double>(i) * step;
            if (out.frames.size() >= kMaxMotionFrames) {
                return make_error(ErrorCode::InvalidArgument,
                                  "more than " + std::to_string(kMaxMotionFrames) +
                                      " frames: pick fewer animations or a lower frame rate");
            }
            out.frames.push_back({.animation = static_cast<std::uint32_t>(a), .time = time});
            const auto features = motion_features(
                out, model, {.animation = static_cast<std::uint32_t>(a), .time = time});
            raw.insert(raw.end(), features.begin(), features.end());
        }
    }
    if (out.frames.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "no frames: the animations are shorter than the trajectory times");
    }

    // Each group of numbers (a bone's place, a bone's speed, the path's places, its facings) is
    // scaled by its spread, so each counts alike, and the pose's and the path's by how many
    // numbers each has, so the two count alike before their weights.
    const std::size_t count = out.frames.size();
    const std::size_t dims = out.dimensions;
    out.mean.assign(dims, 0.0F);
    out.scale.assign(dims, 0.0F);
    std::vector<double> sums(dims, 0.0);
    for (std::size_t f = 0; f < count; ++f) {
        for (std::size_t d = 0; d < dims; ++d) {
            sums[d] += static_cast<double>(raw[(f * dims) + d]);
        }
    }
    std::vector<double> variance(dims, 0.0);
    for (std::size_t d = 0; d < dims; ++d) {
        out.mean[d] = static_cast<float>(sums[d] / static_cast<double>(count));
    }
    for (std::size_t f = 0; f < count; ++f) {
        for (std::size_t d = 0; d < dims; ++d) {
            const auto off = static_cast<double>(raw[(f * dims) + d] - out.mean[d]);
            variance[d] += off * off;
        }
    }
    const auto group = [&](std::size_t first, std::size_t size, float weight) {
        double total = 0.0;
        for (std::size_t d = first; d < first + size; ++d) {
            total += variance[d] / static_cast<double>(count);
        }
        const double spread = std::sqrt(total / static_cast<double>(size));
        const double scale = static_cast<double>(std::max(weight, 0.0F)) /
                             (spread > 1e-4 ? spread : 1.0) /
                             std::sqrt(static_cast<double>(out.pose_dimensions));
        for (std::size_t d = first; d < first + size; ++d) {
            out.scale[d] = static_cast<float>(scale);
        }
    };
    for (std::size_t b = 0; b < out.bones.size(); ++b) {
        group(b * 6, 3, settings.pose_weight);
        group((b * 6) + 3, 3, settings.pose_weight);
    }
    const std::size_t path = out.pose_dimensions;
    const std::size_t points = out.trajectory_times.size();
    if (points > 0) {
        // Places and facings are interleaved by time: x, z, facing x, facing z.
        double places = 0.0;
        double facings = 0.0;
        for (std::size_t k = 0; k < points; ++k) {
            places += (variance[path + (k * 4)] + variance[path + (k * 4) + 1]);
            facings += (variance[path + (k * 4) + 2] + variance[path + (k * 4) + 3]);
        }
        const auto spread_of = [&](double sum) {
            return std::sqrt(sum / static_cast<double>(count) / static_cast<double>(points * 2));
        };
        const double place_spread = spread_of(places);
        const double facing_spread = spread_of(facings);
        const double weight = static_cast<double>(std::max(settings.trajectory_weight, 0.0F)) /
                              std::sqrt(static_cast<double>(points * 4));
        for (std::size_t k = 0; k < points; ++k) {
            for (std::size_t i = 0; i < 2; ++i) {
                out.scale[path + (k * 4) + i] =
                    static_cast<float>(weight / (place_spread > 1e-4 ? place_spread : 1.0));
                out.scale[path + (k * 4) + 2 + i] =
                    static_cast<float>(weight / (facing_spread > 1e-4 ? facing_spread : 1.0));
            }
        }
    }
    out.features.resize(raw.size());
    for (std::size_t f = 0; f < count; ++f) {
        for (std::size_t d = 0; d < dims; ++d) {
            const std::size_t i = (f * dims) + d;
            out.features[i] = (raw[i] - out.mean[d]) * out.scale[d];
        }
    }
    return out;
}

std::vector<float> motion_features(const MotionDatabase& database, const Model& model,
                                   MotionPoint at) {
    std::vector<float> out;
    out.reserve(database.dimensions);
    const ModelAnimation& animation = model.animations[database.model_animations[at.animation]];
    const double step = 1.0 / 30.0;
    // A speed from the next frame, or from the one before at the end of one that doesn't loop.
    const bool back = !animation.loop && at.time + step > animation.length;
    const double other = back ? at.time - step : at.time + step;
    const std::vector<Vec3> now = bone_places(database, model, animation, at.time);
    const std::vector<Vec3> then = bone_places(database, model, animation, other);
    const auto rate = static_cast<real_t>(back ? -1.0 / step : 1.0 / step);
    for (std::size_t b = 0; b < now.size(); ++b) {
        const Vec3 speed = (then[b] - now[b]) * rate;
        for (const real_t v : {now[b].x, now[b].y, now[b].z, speed.x, speed.y, speed.z}) {
            out.push_back(static_cast<float>(v));
        }
    }
    const world::Affine3D into_root = root_at(model, animation, database.root, at.time).inverse();
    for (const float ahead : database.trajectory_times) {
        const world::Affine3D later = into_root * root_at(model, animation, database.root,
                                                          at.time + static_cast<double>(ahead));
        const Vec3 facing = unit(flat(later.basis({0.0F, 0.0F, 1.0F})));
        for (const real_t v : {later.origin.x, later.origin.z, facing.x, facing.z}) {
            out.push_back(static_cast<float>(v));
        }
    }
    return out;
}

std::vector<float> motion_query(const MotionDatabase& database, const Model& model,
                                std::optional<MotionPoint> playing, Vec3 velocity, Vec3 facing) {
    std::vector<float> out(database.dimensions, 0.0F);
    if (playing) {
        const auto features = motion_features(database, model, *playing);
        std::copy_n(features.begin(), database.pose_dimensions, out.begin());
    }
    // Into the root's space: it stays at rest, as the model is drawn.
    const Quat rest = turn_of(database.root_rest);
    const Vec3 moving = flat(scene3d::xform_inv(rest, flat(velocity)));
    Vec3 way = unit(flat(scene3d::xform_inv(rest, flat(facing))));
    if (way == Vec3{}) {
        way = unit(moving);
    }
    if (way == Vec3{}) {
        way = {0.0F, 0.0F, 1.0F};
    }
    const std::size_t path = database.pose_dimensions;
    for (std::size_t k = 0; k < database.trajectory_times.size(); ++k) {
        const auto ahead = static_cast<real_t>(database.trajectory_times[k]);
        out[path + (k * 4)] = static_cast<float>(moving.x * ahead);
        out[path + (k * 4) + 1] = static_cast<float>(moving.z * ahead);
        out[path + (k * 4) + 2] = static_cast<float>(way.x);
        out[path + (k * 4) + 3] = static_cast<float>(way.z);
    }
    for (std::size_t d = 0; d < database.dimensions; ++d) {
        out[d] = (out[d] - database.mean[d]) * database.scale[d];
    }
    return out;
}

std::vector<MotionMatch> motion_search(const MotionDatabase& database, std::span<const float> query,
                                       std::size_t count, bool pose) {
    std::vector<MotionMatch> out;
    const std::size_t dims = database.dimensions;
    if (query.size() != dims || count == 0) {
        return out;
    }
    out.reserve(std::min(count, database.frames.size()) + 1);
    for (std::size_t f = 0; f < database.frames.size(); ++f) {
        const float* features = database.features.data() + (f * dims);
        float pose_cost = 0.0F;
        if (pose) {
            for (std::size_t d = 0; d < database.pose_dimensions; ++d) {
                const float off = features[d] - query[d];
                pose_cost += off * off;
            }
        }
        float cost = pose_cost;
        for (std::size_t d = database.pose_dimensions; d < dims; ++d) {
            const float off = features[d] - query[d];
            cost += off * off;
        }
        if (out.size() == count && cost >= out.back().cost) {
            continue;
        }
        const MotionMatch match{.frame = f, .cost = cost, .pose_cost = pose_cost};
        out.insert(std::ranges::upper_bound(out, cost, std::less<>{}, &MotionMatch::cost), match);
        if (out.size() > count) {
            out.pop_back();
        }
    }
    return out;
}

RootMotion root_motion(const MotionDatabase& database, const Model& model, MotionPoint from,
                       double seconds) {
    const ModelAnimation& animation = model.animations[database.model_animations[from.animation]];
    const world::Affine3D moved = root_at(model, animation, database.root, from.time).inverse() *
                                  root_at(model, animation, database.root, from.time + seconds);
    return {.position = moved.origin, .rotation = turn_of(moved)};
}

MotionSettings motion_settings(const world::MotionMatcher3D& matcher) {
    return {.animations = matcher.animations,
            .root = matcher.root,
            .bones = matcher.bones,
            .trajectory_times = matcher.trajectory_times,
            .pose_weight = matcher.pose_weight,
            .trajectory_weight = matcher.trajectory_weight,
            .frame_rate = 30.0F};
}

// ---- The motion_matching system ----

struct MotionMatching::State {
    struct Built {
        std::shared_ptr<const Model> model;
        std::shared_ptr<const MotionDatabase> database;
        std::string error;
        bool used = true;
    };
    asset::Assets* assets;
    std::map<std::string, Built> built;

    // The model and database a matcher plays, built once for its settings and model.
    const Built& get(const world::MotionMatcher3D& matcher) {
        std::string key = matcher.library + '\n' + matcher.root;
        for (const auto& name : matcher.animations) {
            key += "\na:" + name;
        }
        for (const auto& name : matcher.bones) {
            key += "\nb:" + name;
        }
        for (const float time : matcher.trajectory_times) {
            key += "\nt:" + std::to_string(time);
        }
        key += "\nw:" + std::to_string(matcher.pose_weight) + "," +
               std::to_string(matcher.trajectory_weight);
        Built& entry = built[key];
        entry.used = true;
        auto loaded = assets->load<Model>(matcher.library);
        if (!loaded) {
            entry = Built{.model = nullptr, .database = nullptr, .error = loaded.error().message};
            return entry;
        }
        const std::shared_ptr<const Model> model = loaded.value().share();
        if (model == entry.model && (entry.database != nullptr || !entry.error.empty())) {
            return entry;
        }
        entry = Built{.model = model, .database = nullptr, .error = {}};
        auto database = build_motion_database(*model, motion_settings(matcher));
        if (!database) {
            entry.error = database.error().message;
        } else {
            entry.database = std::make_shared<const MotionDatabase>(std::move(database).value());
        }
        return entry;
    }
};

MotionMatching::MotionMatching(asset::Assets& assets)
    : state_(std::make_unique<State>(State{.assets = &assets, .built = {}})) {}

MotionMatching::~MotionMatching() = default;

void MotionMatching::run(world::World& world, double tick_seconds) {
    for (auto& [key, entry] : state_->built) {
        entry.used = false;
    }
    auto view = world.ecs().view<world::MotionMatcher3D>();
    for (const entt::entity entity : view) {
        auto& matcher = view.get<world::MotionMatcher3D>(entity);
        if (!matcher.active) {
            continue;
        }
        if (matcher.library.empty()) {
            matcher.invalid = "no library: set library to a model file with animations";
            continue;
        }
        const State::Built& built = state_->get(matcher);
        if (built.database == nullptr) {
            matcher.invalid = matcher.library + ": " + built.error;
            continue;
        }
        matcher.invalid.clear();
        const MotionDatabase& database = *built.database;
        const Model& model = *built.model;
        const auto index_of = [&](const std::string& name) -> std::optional<std::uint32_t> {
            const auto found = std::ranges::find(database.animations, name);
            if (name.empty() || found == database.animations.end()) {
                return std::nullopt;
            }
            return static_cast<std::uint32_t>(found - database.animations.begin());
        };
        const auto animation_of = [&](std::uint32_t index) -> const ModelAnimation& {
            return model.animations[database.model_animations[index]];
        };

        // Move on what plays, and take the root's motion.
        RootMotion moved;
        bool ended = false;
        std::optional<std::uint32_t> current = index_of(matcher.animation);
        if (current) {
            const ModelAnimation& animation = animation_of(*current);
            const double time = std::isfinite(matcher.time) ? matcher.time : 0.0;
            moved =
                root_motion(database, model, {.animation = *current, .time = time}, tick_seconds);
            const double next = time + tick_seconds;
            ended = !animation.loop && next >= animation.length;
            matcher.time = wrapped(animation, next);
        }
        const std::optional<std::uint32_t> previous = index_of(matcher.previous);
        if (previous && matcher.blend < 1.0F) {
            const ModelAnimation& animation = animation_of(*previous);
            const double time = std::isfinite(matcher.previous_time) ? matcher.previous_time : 0.0;
            const RootMotion before =
                root_motion(database, model, {.animation = *previous, .time = time}, tick_seconds);
            const float blend = std::clamp(matcher.blend, 0.0F, 1.0F);
            moved.position =
                before.position + ((moved.position - before.position) * static_cast<real_t>(blend));
            moved.rotation = scene3d::slerp(before.rotation, moved.rotation, blend);
            matcher.previous_time = wrapped(animation, time + tick_seconds);
        }
        matcher.blend =
            matcher.blend_time > 0.0F
                ? std::min(1.0F, matcher.blend +
                                     static_cast<float>(tick_seconds /
                                                        static_cast<double>(matcher.blend_time)))
                : 1.0F;
        if (matcher.blend >= 1.0F) {
            matcher.previous.clear();
            matcher.previous_time = 0.0;
        }
        matcher.since_search += static_cast<float>(tick_seconds);

        // Search when it is time to, or when nothing plays or it ran out.
        if (!current || ended || matcher.since_search + 1e-6F >= matcher.search_interval) {
            matcher.since_search = 0.0F;
            const std::optional<MotionPoint> playing =
                current ? std::optional<MotionPoint>(
                              MotionPoint{.animation = *current, .time = matcher.time})
                        : std::nullopt;
            const auto query =
                motion_query(database, model, playing, matcher.velocity, matcher.facing);
            const auto best = motion_search(database, query, 1, playing.has_value());
            if (!best.empty()) {
                const MotionFrame& frame = database.frames[best.front().frame];
                // Rounding leaves a few bits of cost on an exact match.
                matcher.cost = best.front().cost > 1e-6F ? best.front().cost : 0.0F;
                bool same = false;
                if (current && frame.animation == *current && !ended) {
                    const ModelAnimation& animation = animation_of(*current);
                    double gap = std::abs(frame.time - matcher.time);
                    if (animation.loop) {
                        gap = std::min(gap, animation.length - gap);
                    }
                    same = gap < kSameFrame;
                }
                if (!same) {
                    if (current) {
                        matcher.previous = matcher.animation;
                        matcher.previous_time = matcher.time;
                        matcher.blend = matcher.blend_time > 0.0F ? 0.0F : 1.0F;
                    } else {
                        matcher.blend = 1.0F;
                    }
                    if (matcher.blend >= 1.0F) {
                        matcher.previous.clear();
                        matcher.previous_time = 0.0;
                    }
                    matcher.animation = database.animations[frame.animation];
                    matcher.time = frame.time;
                }
            }
        }

        // The root's motion, from its space at rest into the entity's.
        const Quat rest = turn_of(database.root_rest);
        matcher.root_motion_position = rotate(rest, moved.position);
        matcher.root_motion_rotation = scene3d::normalized(
            scene3d::multiply(scene3d::multiply(rest, moved.rotation), scene3d::inverse(rest)));
    }
    std::erase_if(state_->built, [](const auto& entry) { return !entry.second.used; });
}

std::optional<std::vector<scene3d::ClipSample>> MotionMatching::clips(const world::World& world,
                                                                      entt::entity entity) const {
    const auto* matcher = world.ecs().try_get<const world::MotionMatcher3D>(entity);
    if (matcher == nullptr || matcher->library.empty() || matcher->animation.empty()) {
        return std::nullopt;
    }
    auto loaded = state_->assets->load<Model>(matcher->library);
    if (!loaded) {
        return std::nullopt;
    }
    std::shared_ptr<const Model> model = loaded.value().share();
    // The root stays at rest: its motion is the game's to apply.
    const std::map<std::string, float> root{{matcher->root, 0.0F}};
    std::vector<scene3d::ClipSample> out;
    const float blend = std::clamp(matcher->blend, 0.0F, 1.0F);
    if (!matcher->previous.empty() && blend < 1.0F) {
        out.push_back({.model = matcher->library,
                       .animation = matcher->previous,
                       .time = matcher->previous_time,
                       .weight = 1.0F - blend,
                       .node_weights = root,
                       .source = model});
    }
    out.push_back({.model = matcher->library,
                   .animation = matcher->animation,
                   .time = matcher->time,
                   .weight = out.empty() ? 1.0F : blend,
                   .node_weights = root,
                   .source = std::move(model)});
    return out;
}

} // namespace slash::animation
