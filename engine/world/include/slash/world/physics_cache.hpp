#pragma once


#include "slash/core/math.hpp"

#include <cstdint>
#include <entt/entity/entity.hpp>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace slash::world {

class World;

struct CacheSample {
    double time = 0.0;
    Vec3 position;
    Vec3 rotation;
};

struct CacheTrack {
    int dimensions = 3;
    std::vector<CacheSample> samples;
    bool destroyed = false;
};

class PhysicsCache {
public:
    PhysicsCache(std::set<entt::entity> only, std::uint64_t start_tick)
        : only_(std::move(only)), start_tick_(start_tick) {}

    [[nodiscard]] bool records(entt::entity entity) const {
        return only_.empty() || only_.contains(entity);
    }
    void add(const std::string& id, int dimensions, std::uint64_t tick, double seconds,
             Vec3 position, Vec3 rotation);
    void add_start(const std::string& id, int dimensions, Vec3 position, Vec3 rotation);

    [[nodiscard]] std::map<std::string, CacheTrack>& tracks() noexcept { return tracks_; }
    [[nodiscard]] const std::map<std::string, CacheTrack>& tracks() const noexcept {
        return tracks_;
    }
    [[nodiscard]] std::uint64_t start_tick() const noexcept { return start_tick_; }

private:
    std::set<entt::entity> only_;
    std::uint64_t start_tick_ = 0;
    std::map<std::string, CacheTrack> tracks_;
};

PhysicsCache& start_physics_cache(World& world, std::set<entt::entity> only);
[[nodiscard]] PhysicsCache* physics_cache(World& world);
void stop_physics_cache(World& world);

}
