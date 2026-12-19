#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/net/peer.hpp"

#include <cstdint>
#include <entt/entity/fwd.hpp>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slash::world {
class World;
}

namespace slash::net {

enum class RpcMode : std::uint8_t {
    Disabled,
    AnyPeer,
    Authority,
};

struct RpcConfig {
    RpcMode mode = RpcMode::Authority;
    bool call_local = false;
    TransferMode transfer_mode = TransferMode::Reliable;
    int channel = 0;
    std::string component{}; // NOLINT(readability-redundant-member-init)
};

using RpcFunction =
    std::function<void(world::World& world, entt::entity entity, const json::Value& args)>;

using SpawnFunction = std::function<Result<entt::entity>(world::World& world, std::string_view id,
                                                         const json::Value& data)>;
using EnterFunction = std::function<void(world::World& world, entt::entity entity)>;
using VisibilityFilter = std::function<bool(int peer)>;

using PredictFunction = std::function<void(world::World& world, entt::entity entity,
                                           const json::Value& input, double seconds)>;

struct PredictionStatus {
    std::string entity;
    int controller = 0;
    int pending = 0;
    std::uint32_t acked = 0;
    int corrections = 0;
    double error = 0.0;
    double server_tick = 0.0;

    friend bool operator==(const PredictionStatus&, const PredictionStatus&) = default;
};

struct RawPacket {
    int peer = 0;
    std::vector<std::uint8_t> bytes;
};

class Multiplayer {
public:
    explicit Multiplayer(world::World& world);
    ~Multiplayer();
    Multiplayer(const Multiplayer&) = delete;
    Multiplayer& operator=(const Multiplayer&) = delete;

    Result<void> set_peer(std::shared_ptr<Peer> peer);
    [[nodiscard]] Peer& peer() const;

    void poll(double seconds = 0.0);

    [[nodiscard]] int unique_id() const;
    [[nodiscard]] bool is_server() const;
    [[nodiscard]] std::vector<int> peer_ids() const;
    [[nodiscard]] int remote_sender_id() const;

    void set_server_relay(bool enabled);
    [[nodiscard]] bool server_relay() const;
    void set_refuse_new_connections(bool refuse);

    using AuthCallback = std::function<void(int peer, std::span<const std::uint8_t> data)>;
    void set_auth_callback(AuthCallback callback);
    void set_auth_timeout(double seconds);
    Result<void> send_auth(int peer, std::span<const std::uint8_t> data);
    Result<void> complete_auth(int peer);
    [[nodiscard]] std::vector<int> authenticating_peer_ids() const;

    void disconnect_peer(int peer);

    Result<void> send_bytes(std::span<const std::uint8_t> bytes, int peer = kTargetPeerBroadcast,
                            TransferMode mode = TransferMode::Reliable, int channel = 0);
    std::vector<RawPacket> take_packets();

    void set_authority(std::string_view entity, int peer, bool recursive = true);
    [[nodiscard]] int authority(std::string_view entity) const;
    [[nodiscard]] bool is_authority(std::string_view entity) const;

    void add_rpc(std::string name, RpcConfig config, RpcFunction function);
    Result<void> rpc(std::string_view entity, std::string_view method, const json::Value& args = {},
                     int peer = kTargetPeerBroadcast);

    Result<entt::entity> spawn(std::string_view spawner, std::string_view id,
                               const json::Value& data = {});
    void set_spawn_function(std::string_view spawner, SpawnFunction function);
    void set_enter_function(std::string_view spawner, EnterFunction function);

    void set_visibility_for(std::string_view synchronizer, int peer, bool visible);
    [[nodiscard]] bool visibility_for(std::string_view synchronizer, int peer) const;
    void add_visibility_filter(std::string_view synchronizer, VisibilityFilter filter);
    void clear_visibility_filters(std::string_view synchronizer);
    void update_visibility(std::string_view synchronizer, int peer = 0);

    void set_max_sync_packet_size(int bytes);
    void set_max_delta_packet_size(int bytes);

    [[nodiscard]] bool has_rpc(std::string_view name) const;
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> spawned() const;
    [[nodiscard]] std::vector<std::string> synchronizers() const;

    void add_prediction(std::string name, PredictFunction function);
    [[nodiscard]] bool has_prediction(std::string_view name) const;
    Result<std::uint32_t> input(std::string_view id, const json::Value& input);
    [[nodiscard]] std::vector<PredictionStatus> predictions() const;
    void update_prediction(double seconds);

    [[nodiscard]] double view_tick(int peer) const;
    double rewind(double tick, const std::function<void()>& check);

    void rebind();

private:
    friend void install(world::World& world);
    struct State;
    struct Prediction;
    struct PredictionDeleter {
        void operator()(Prediction* prediction) const;
    };
    std::unique_ptr<State> state_;
    std::unique_ptr<Prediction, PredictionDeleter> prediction_;

    static Prediction* make_prediction(world::World& world);

    void send_prediction(int to, std::uint8_t command, std::string_view payload);
    void receive_prediction(int from, std::uint8_t command, std::string_view payload);
    void reset_prediction();
};

void install(world::World& world);
[[nodiscard]] Multiplayer& multiplayer(world::World& world);

}
