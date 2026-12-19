// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#pragma once

#include "slash/xr/xr.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace slash::xr::detail {

struct Signal {
    enum class Kind : std::uint8_t {
        PoseChanged,
        PoseLost,
        ButtonPressed,
        ButtonReleased,
        FloatChanged,
        Vector2Changed,
        ProfileChanged,
    };
    Kind kind = Kind::PoseChanged;
    std::string tracker;
    std::string name;
    Input value;
};

struct NodeState {
    std::string tracker;
    std::string pose;
    std::uint64_t generation = 0;
    bool tracking = false;
};

struct Data {
    Settings settings;
    float world_scale = 1.0F;
    world::Affine3D world_origin;
    world::Affine3D reference_frame;
    std::map<std::string, Tracker, std::less<>> trackers;
    std::map<std::string, std::uint64_t, std::less<>> generations;
    std::uint64_t next_generation = 1;
    std::vector<Signal> signals;
    std::map<std::string, NodeState, std::less<>> nodes;
};

struct Server {
    Data data;
    std::vector<std::shared_ptr<Interface>> interfaces;
    Interface* primary = nullptr;
    TestInterface* test = nullptr;
    bool quiet = false;

    void run(world::World& world);
    void route(world::World& world);
    void signal(Signal signal);
    void emit(world::World& world, std::string kind, json::Value event) const;
};

[[nodiscard]] Server* server_of(const world::World& world);
[[nodiscard]] Server& server(world::World& world);

}
