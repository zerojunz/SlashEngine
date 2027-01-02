#pragma once

#include "slash/net/peer.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace slash::net {

bool enet_supported();

class ENetPeer final : public Peer {
public:
    ENetPeer();
    ~ENetPeer() override;

    Result<void> create_server(int port, int max_clients = 32, int max_channels = 0,
                               int in_bandwidth = 0, int out_bandwidth = 0);
    Result<void> create_client(std::string_view address, int port, int channel_count = 0,
                               int in_bandwidth = 0, int out_bandwidth = 0, int local_port = 0);
    Result<void> set_bind_ip(std::string_view ip);

    [[nodiscard]] int local_port() const;
    [[nodiscard]] int round_trip_time(int peer) const;

    void flush();
    void set_immediate_flush(bool enabled);
    [[nodiscard]] bool immediate_flush() const;

    void set_target_peer(int peer) override;
    [[nodiscard]] int packet_peer() const override;
    [[nodiscard]] TransferMode packet_mode() const override;
    [[nodiscard]] int packet_channel() const override;
    void disconnect_peer(int peer, bool force = false) override;
    [[nodiscard]] bool is_server() const override;
    [[nodiscard]] bool is_server_relay_supported() const override;
    void poll() override;
    void close() override;
    [[nodiscard]] int unique_id() const override;
    [[nodiscard]] ConnectionStatus connection_status() const override;
    [[nodiscard]] int available_packet_count() const override;
    Result<std::span<const std::uint8_t>> get_packet() override;
    Result<void> put_packet(std::span<const std::uint8_t> packet) override;
    [[nodiscard]] int max_packet_size() const override;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
