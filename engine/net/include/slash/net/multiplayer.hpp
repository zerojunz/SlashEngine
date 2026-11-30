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
} // namespace slash::world

namespace slash::net {

// Who may call a remote procedure.
enum class RpcMode : std::uint8_t {
    Disabled,  // no one
    AnyPeer,   // every peer
    Authority, // only the entity's multiplayer authority (the default)
};

// How a remote procedure is called.
struct RpcConfig {
    RpcMode mode = RpcMode::Authority;
    bool call_local = false; // also runs on the peer that calls it
    TransferMode transfer_mode = TransferMode::Reliable;
    int channel = 0;
    // The component an entity needs for the call to be one of its own; "" for every entity.
    std::string component{}; // NOLINT(readability-redundant-member-init)
};

// Runs a remote procedure on an entity. Multiplayer::remote_sender_id says who called it.
using RpcFunction =
    std::function<void(world::World& world, entt::entity entity, const json::Value& args)>;

// Makes the entity a custom spawn becomes, with the ID given, from the data passed to
// Multiplayer::spawn, on every peer, as a NetSpawner's spawn_function. The spawner then
// places it under its spawn_path.
using SpawnFunction = std::function<Result<entt::entity>(world::World& world, std::string_view id,
                                                         const json::Value& data)>;
// Runs on a peer that receives a spawn, once the entity is placed and before its synchronizers
// start, as a spawned scene's _enter_tree: the place to set its multiplayer authority.
using EnterFunction = std::function<void(world::World& world, entt::entity entity)>;
// Whether a synchronizer is visible to a peer.
using VisibilityFilter = std::function<bool(int peer)>;

// Runs one input on an entity with a NetPredict for one tick of seconds: moves it as the game's
// code does. The controller runs it when it predicts and again when it replays after a
// correction, and the server when the input arrives, so it must change only the entity, from
// the input and the entity's own state, the same way each time.
using PredictFunction = std::function<void(world::World& world, entt::entity entity,
                                           const json::Value& input, double seconds)>;

// What a peer knows of an entity it predicts or shows.
struct PredictionStatus {
    std::string entity;
    int controller = 0;
    int pending = 0;          // inputs run but not yet answered by the server
    std::uint32_t acked = 0;  // the last input the server ran
    int corrections = 0;      // times the controller took the server's state
    double error = 0.0;       // the difference found at the last answer
    double server_tick = 0.0; // the newest server tick heard, or the one shown when behind

    friend bool operator==(const PredictionStatus&, const PredictionStatus&) = default;
};

// A raw packet a peer sent with send_bytes.
struct RawPacket {
    int peer = 0;
    std::vector<std::uint8_t> bytes;
};

// A world's multiplayer: it runs on a Peer, admits the peers that
// join (through authentication when there is a callback), tells clients about each other
// through the server and relays their packets, sends raw packets and calls remote procedures on
// entities, which are named by ID. Its events are world events,
// with data {"peer": id}: peer_connected, peer_disconnected, connected_to_server,
// connection_failed, server_disconnected, peer_authenticating, peer_authentication_failed and
// peer_packet (data {"peer", "size"}). It starts offline: a server alone.
//
// It also replicates: each NetSpawner's authority
// spawns the entities placed under its spawn_path on the peers (spawned and despawned events,
// with the entity's ID and data {"spawner"}), and each NetSync's authority sends
// its properties to the peers it is visible to (synchronized and delta_synchronized events, with
// the synchronizer's ID). Only entities with IDs take part; a spawned entity keeps its ID.
class Multiplayer {
public:
    explicit Multiplayer(world::World& world);
    ~Multiplayer();
    Multiplayer(const Multiplayer&) = delete;
    Multiplayer& operator=(const Multiplayer&) = delete;

    // The peer to run on, connecting or connected; null goes back offline. Changing it forgets
    // the peers and caches of the one before.
    Result<void> set_peer(std::shared_ptr<Peer> peer);
    [[nodiscard]] Peer& peer() const;

    // Polls the peer, handles what arrived and replicates. seconds is the world time since the
    // last poll, which replication intervals count, so runs repeat. The multiplayer system calls
    // it at the start of each tick.
    void poll(double seconds = 0.0);

    [[nodiscard]] int unique_id() const;
    [[nodiscard]] bool is_server() const;
    // The connected peers' IDs, sorted.
    [[nodiscard]] std::vector<int> peer_ids() const;
    // The peer whose call or packet is being handled (this peer for a local call), else 0.
    [[nodiscard]] int remote_sender_id() const;

    // Whether the server tells clients about each other and relays their packets (true).
    void set_server_relay(bool enabled);
    [[nodiscard]] bool server_relay() const;
    void set_refuse_new_connections(bool refuse);

    // Authentication: with a callback, joining peers wait until both sides call
    // complete_auth, exchanging send_auth's bytes meanwhile, or are dropped after the timeout
    // (seconds; 0 for none).
    using AuthCallback = std::function<void(int peer, std::span<const std::uint8_t> data)>;
    void set_auth_callback(AuthCallback callback);
    void set_auth_timeout(double seconds);
    Result<void> send_auth(int peer, std::span<const std::uint8_t> data);
    Result<void> complete_auth(int peer);
    [[nodiscard]] std::vector<int> authenticating_peer_ids() const;

    // Disconnects a peer without reporting it.
    void disconnect_peer(int peer);

    // Sends bytes to a peer (0: everyone; minus an ID: all but it).
    Result<void> send_bytes(std::span<const std::uint8_t> bytes, int peer = kTargetPeerBroadcast,
                            TransferMode mode = TransferMode::Reliable, int channel = 0);
    // The raw packets that arrived since the last call.
    std::vector<RawPacket> take_packets();

    // The peer an entity answers to (1 unless set), its multiplayer authority. recursive
    // sets the entities placed under it and those its instanced scene brought too.
    void set_authority(std::string_view entity, int peer, bool recursive = true);
    [[nodiscard]] int authority(std::string_view entity) const;
    [[nodiscard]] bool is_authority(std::string_view entity) const;

    // Registers a remote procedure; every peer registers the same ones.
    void add_rpc(std::string name, RpcConfig config, RpcFunction function);
    // Calls a remote procedure on an entity on a peer (0: every peer; minus an ID: all but it),
    // with one JSON value of arguments (null for none).
    Result<void> rpc(std::string_view entity, std::string_view method, const json::Value& args = {},
                     int peer = kTargetPeerBroadcast);

    // Spawns a custom entity under a spawner's spawn_path on every peer, made by the spawner's
    // spawn function from data, as NetSpawner.spawn. Only the spawner's authority may.
    Result<entt::entity> spawn(std::string_view spawner, std::string_view id,
                               const json::Value& data = {});
    void set_spawn_function(std::string_view spawner, SpawnFunction function);
    void set_enter_function(std::string_view spawner, EnterFunction function);

    // A synchronizer's visibility: public_visibility, else the peers set visible
    // here, and every filter must agree.
    void set_visibility_for(std::string_view synchronizer, int peer, bool visible);
    [[nodiscard]] bool visibility_for(std::string_view synchronizer, int peer) const;
    void add_visibility_filter(std::string_view synchronizer, VisibilityFilter filter);
    void clear_visibility_filters(std::string_view synchronizer);
    // Checks visibility again for a peer (0: every peer), as update_visibility.
    void update_visibility(std::string_view synchronizer, int peer = 0);

    // The largest sync packet (unreliable; 1350 bytes) and delta packet (reliable; 65535).
    void set_max_sync_packet_size(int bytes);
    void set_max_delta_packet_size(int bytes);

    // Whether a remote procedure of that name is registered.
    [[nodiscard]] bool has_rpc(std::string_view name) const;
    // The entities spawners spawned that this peer tracks, with each one's spawner, by ID.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> spawned() const;
    // The synchronizers that are replicating, by ID.
    [[nodiscard]] std::vector<std::string> synchronizers() const;

    // Client-side prediction (NetPredict). Every peer registers the same prediction functions.
    void add_prediction(std::string name, PredictFunction function);
    [[nodiscard]] bool has_prediction(std::string_view name) const;
    // Gives an entity with a NetPredict an input for this tick: on its controller, runs it at
    // once and sends it to the server; on the server, runs it. Returns the input's number.
    Result<std::uint32_t> input(std::string_view id, const json::Value& input);
    // What this peer predicts or shows, by entity ID.
    [[nodiscard]] std::vector<PredictionStatus> predictions() const;
    // On the server, sends each NetPredict's state and keeps where each NetRewind is; on a
    // client, shows the entities it doesn't control, interpolated. The prediction system calls it
    // at the end of each tick.
    void update_prediction(double seconds);

    // Lag compensation (NetRewind). The server tick a peer last showed of the other entities,
    // fractional when it shows them between two; on the server, its own tick for itself.
    [[nodiscard]] double view_tick(int peer) const;
    // Puts every NetRewind back where it was at a server tick (blending between the two kept
    // around it), runs check, then puts them back. The server checks a client's shot with
    // rewind(view_tick(client), ...). Returns the tick used, clamped to what was kept.
    double rewind(double tick, const std::function<void()>& check);

    // After the world's entities were put back from a copy (undo, or a session's failed
    // command), points what it tracks at the entities that now have the same IDs, so they are
    // not despawned and spawned again on the other peers.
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

    // Sends a prediction packet (multiplayer.cpp), and takes one in (prediction.cpp).
    void send_prediction(int to, std::uint8_t command, std::string_view payload);
    void receive_prediction(int from, std::uint8_t command, std::string_view payload);
    void reset_prediction();
};

// Gives a world its multiplayer, offline, the multiplayer system (priority -950, after input)
// that polls it each tick, the multiplayer_visibility system (priority 955, after physics)
// that updates the visibility of synchronizers whose visibility_update_mode is "physics", and
// the prediction system (priority 1220, last) that sends predicted entities' states.
void install(world::World& world);
// The world's multiplayer; install first.
[[nodiscard]] Multiplayer& multiplayer(world::World& world);

} // namespace slash::net
