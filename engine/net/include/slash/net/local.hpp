#pragma once

// A network inside one program, with lag and loss on demand, as Unreal's network emulation
// (PktLag, PktLoss): a LocalNetwork links a server and its clients in memory, so tests, examples
// and agents play a multiplayer game in one process, with or without a slow link, and the same
// run gives the same result every time.

#include "slash/net/peer.hpp"

#include <cstdint>
#include <memory>
#include <utility>

namespace slash::net {

class LocalPeer;

// How a LocalNetwork's link behaves, counted in polls (a world's ticks) so runs repeat.
struct LocalLink {
    int latency = 0;        // polls of the receiver a packet waits before it arrives
    float loss = 0.0F;      // the share of unreliable packets lost, 0 to 1; reliable ones arrive
    std::uint32_t seed = 1; // the loss's random sequence

    friend bool operator==(const LocalLink&, const LocalLink&) = default;
};

// An in-memory network: one server (host) and clients (join), which relay as ENet's server does.
class LocalNetwork {
public:
    explicit LocalNetwork(LocalLink link = {});
    ~LocalNetwork();
    LocalNetwork(const LocalNetwork&) = delete;
    LocalNetwork& operator=(const LocalNetwork&) = delete;

    // The server, peer 1; fails when the network has one.
    Result<std::shared_ptr<LocalPeer>> host();
    // A client, connecting: connected once both it and the server have polled through the link's
    // latency. IDs go 2, 3, 4 in the order clients join, unless one is given (above 1).
    Result<std::shared_ptr<LocalPeer>> join(int id = 0);

    void set_link(const LocalLink& link);
    [[nodiscard]] LocalLink link() const;

    [[nodiscard]] bool has_server() const;

    // Networks by port in this program, for sessions to host and join by port as they would over
    // ENet. open gives a port's network with the link set, made if need be (port 0 picks the
    // lowest free one), and fails when that port's network has a server; find gives a port's
    // network, or null.
    static Result<std::pair<int, std::shared_ptr<LocalNetwork>>> open(int port, LocalLink link);
    [[nodiscard]] static std::shared_ptr<LocalNetwork> find(int port);

    struct Impl;

private:
    std::shared_ptr<Impl> impl_;
};

// One end of a LocalNetwork.
class LocalPeer final : public Peer {
public:
    LocalPeer(std::shared_ptr<LocalNetwork::Impl> network, int id);
    ~LocalPeer() override;

    [[nodiscard]] bool is_server_relay_supported() const override { return true; }
    void set_target_peer(int peer) override { target_ = peer; }
    [[nodiscard]] int packet_peer() const override;
    [[nodiscard]] TransferMode packet_mode() const override;
    [[nodiscard]] int packet_channel() const override;
    void disconnect_peer(int peer, bool force = false) override;
    [[nodiscard]] bool is_server() const override { return id_ == kTargetPeerServer; }
    void poll() override;
    void close() override;
    [[nodiscard]] int unique_id() const override;
    [[nodiscard]] ConnectionStatus connection_status() const override;
    [[nodiscard]] int available_packet_count() const override;
    Result<std::span<const std::uint8_t>> get_packet() override;
    Result<void> put_packet(std::span<const std::uint8_t> packet) override;
    [[nodiscard]] int max_packet_size() const override { return kMaxPacketSize; }

    static constexpr int kMaxPacketSize = 1 << 20;

private:
    friend class LocalNetwork;
    friend struct LocalNetwork::Impl;
    struct Inbox;

    std::shared_ptr<LocalNetwork::Impl> network_;
    int id_;
    int target_ = kTargetPeerBroadcast;
    ConnectionStatus status_ = ConnectionStatus::Connecting;
    std::unique_ptr<Inbox> inbox_;
};

} // namespace slash::net
