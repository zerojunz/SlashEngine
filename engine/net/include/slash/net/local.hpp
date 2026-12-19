#pragma once


#include "slash/net/peer.hpp"

#include <cstdint>
#include <memory>
#include <utility>

namespace slash::net {

class LocalPeer;

struct LocalLink {
    int latency = 0;
    float loss = 0.0F;
    std::uint32_t seed = 1;

    friend bool operator==(const LocalLink&, const LocalLink&) = default;
};

class LocalNetwork {
public:
    explicit LocalNetwork(LocalLink link = {});
    ~LocalNetwork();
    LocalNetwork(const LocalNetwork&) = delete;
    LocalNetwork& operator=(const LocalNetwork&) = delete;

    Result<std::shared_ptr<LocalPeer>> host();
    Result<std::shared_ptr<LocalPeer>> join(int id = 0);

    void set_link(const LocalLink& link);
    [[nodiscard]] LocalLink link() const;

    [[nodiscard]] bool has_server() const;

    static Result<std::pair<int, std::shared_ptr<LocalNetwork>>> open(int port, LocalLink link);
    [[nodiscard]] static std::shared_ptr<LocalNetwork> find(int port);

    struct Impl;

private:
    std::shared_ptr<Impl> impl_;
};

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

}
