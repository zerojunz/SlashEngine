// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once


#include "slash/animation/animation.hpp"
#include "slash/asset/assets.hpp"
#include "slash/core/math.hpp"
#include "slash/core/result.hpp"
#include "slash/scene3d/model.hpp"
#include "slash/world/component_registry.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::animation::detail {

inline constexpr double kCmpEpsilon = 0.00001;
[[nodiscard]] bool is_equal_approx(double a, double b);
[[nodiscard]] bool is_zero_approx(double value);
[[nodiscard]] bool is_equal_approx(float a, float b);
[[nodiscard]] bool is_zero_approx(float value);
[[nodiscard]] bool is_less_approx(double a, double b);
[[nodiscard]] bool is_less_or_equal_approx(double a, double b);
[[nodiscard]] bool is_greater_approx(double a, double b);
[[nodiscard]] bool is_greater_or_equal_approx(double a, double b);
[[nodiscard]] double fposmod(double x, double y);
[[nodiscard]] double pingpong(double value, double length);

[[nodiscard]] json::Value zero_of(const json::Value& value);

enum class LoopedFlag : std::uint8_t { None, End, Start };

[[nodiscard]] std::vector<const Key*> keys_in_range(const Track& track, double length,
                                                    LoopMode loop, double time, double delta,
                                                    LoopedFlag looped);
[[nodiscard]] const Key* find_key(const Track& track, double length, double time, bool nearest,
                                  bool limit);

class CheckedFiles {
public:
    explicit CheckedFiles(const world::FileReader& reader) : reader_(reader) {}

    [[nodiscard]] const Result<scene3d::Model>& model(const std::string& path);
    [[nodiscard]] const Result<AnimationLibrary>& library(const std::string& path);
    [[nodiscard]] const scene3d::ModelAnimation* clip(const std::string& model,
                                                      const std::string& animation);

private:
    const world::FileReader& reader_;
    std::map<std::string, Result<scene3d::Model>, std::less<>> models_;
    std::map<std::string, Result<AnimationLibrary>, std::less<>> libraries_;
};

class LibraryCache {
public:
    struct Resolved {
        std::optional<Target> target;
        std::string error;
    };
    struct Entry {
        asset::Handle<AnimationLibrary> file;
        asset::Handle<scene3d::Model> model;
        std::map<std::string, asset::Handle<scene3d::Model>, std::less<>> models;
        AnimationLibrary library;
        std::shared_ptr<const scene3d::Model> nodes;
        std::vector<std::uint64_t> versions;
        std::uint64_t version = 0;
        std::uint64_t resolved = 0;
        std::uint64_t types = 0;
        std::map<std::string, std::vector<Resolved>, std::less<>> targets;
        bool used = false;
    };
    using Warn = std::function<void(const std::string& message)>;

    explicit LibraryCache(asset::Assets& assets) : assets_(&assets) {}

    Entry* get(const std::string& path, const Warn& warn);
    [[nodiscard]] const scene3d::Model* model(const std::string& path, const Warn& warn,
                                              std::uint64_t* version = nullptr);
    static const std::vector<Resolved>& targets(Entry& entry, const std::string& name,
                                                const Animation& animation,
                                                const world::ComponentRegistry& components);
    void begin();
    void end();

private:
    void refresh(Entry& entry, const std::string& path, const Warn& warn);

    asset::Assets* assets_;
    std::uint64_t builds_ = 0;
    std::map<std::string, Entry, std::less<>> entries_;
    struct UsedModel {
        asset::Handle<scene3d::Model> handle;
        bool used = false;
    };
    std::map<std::string, UsedModel, std::less<>> models_;
};

enum class Mixer : std::uint8_t { Player, Tree };
struct AudioTrackTick {
    entt::entity owner = entt::null;
    Mixer mixer = Mixer::Player;
    entt::entity on = entt::null;
    std::string animation_name;
    const Animation* animation = nullptr;
    std::size_t track_index = 0;
    const Track* track = nullptr;
    double time = 0.0;
    bool backward = false;
    float blend = 1.0F;
    const Key* key = nullptr;
    bool seeked = false;
    int polyphony = 32;
};
void begin_audio(world::World& world, entt::entity owner, Mixer mixer);
Result<void> audio_track_tick(world::World& world, const AudioTrackTick& tick);
void end_audio(world::World& world, entt::entity owner, Mixer mixer);
void stop_audio(world::World& world, entt::entity owner, Mixer mixer);
void sweep_audio(world::World& world);
void reset_audio(world::World& world);

Result<void> play_started(world::World& world, LibraryCache& cache, entt::entity entity,
                          const std::string& name);
Result<bool> seek_started(world::World& world, LibraryCache& cache, entt::entity entity,
                          const std::string& name, double since, int depth, bool past_end);

[[nodiscard]] std::vector<std::array<int, 3>> delaunay(const std::vector<Vec2>& input);

template <typename Map>
std::vector<std::string_view> names_of(const Map& map) {
    std::vector<std::string_view> names;
    names.reserve(map.size());
    for (const auto& [name, value] : map) {
        names.emplace_back(name);
    }
    return names;
}

}
