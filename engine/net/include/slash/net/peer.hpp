#pragma once

#include "slash/core/result.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace slash::net {

enum class TransferMode : std::uint8_t {
    Unreliable,
    UnreliableOrdered,
    Reliable,
};

enum class ConnectionStatus : std::uint8_t { Disconnected, Connecting, Connected };

inline constexpr int kTargetPeerBroadcast = 0;
inline constexpr int kTargetPeerServer = 1;

struct PeerEvent {
    enum class Kind : std::uint8_t { Connected, Disconnected };
    Kind kind = Kind::Connected;
    int peer = 0;

    friend bool operator==(const PeerEvent&, const PeerEvent&) = default;
};

class Peer {
public:
    Peer() = default;
    Peer(const Peer&) = delete;
    Peer& operator=(const Peer&) = delete;
    virtual ~Peer() = default;

    virtual void set_transfer_channel(int channel) { transfer_channel_ = channel; }
    [[nodiscard]] int transfer_channel() const { return transfer_channel_; }
    virtual void set_transfer_mode(TransferMode mode) { transfer_mode_ = mode; }
    [[nodiscard]] TransferMode transfer_mode() const { return transfer_mode_; }

    virtual void set_refuse_new_connections(bool refuse) { refuse_connections_ = refuse; }
    [[nodiscard]] bool is_refusing_new_connections() const { return refuse_connections_; }
    [[nodiscard]] virtual bool is_server_relay_supported() const { return false; }

    virtual void set_target_peer(int peer) = 0;

    [[nodiscard]] virtual int packet_peer() const = 0;
    [[nodiscard]] virtual TransferMode packet_mode() const = 0;
    [[nodiscard]] virtual int packet_channel() const = 0;

    virtual void disconnect_peer(int peer, bool force = false) = 0;

    [[nodiscard]] virtual bool is_server() const = 0;

    virtual void poll() = 0;
    virtual void close() = 0;

    [[nodiscard]] virtual int unique_id() const = 0;
    [[nodiscard]] virtual ConnectionStatus connection_status() const = 0;

    [[nodiscard]] virtual int available_packet_count() const = 0;
    virtual Result<std::span<const std::uint8_t>> get_packet() = 0;
    virtual Result<void> put_packet(std::span<const std::uint8_t> packet) = 0;
    [[nodiscard]] virtual int max_packet_size() const = 0;

    std::vector<PeerEvent> take_events();

protected:
    void peer_connected(int peer);
    void peer_disconnected(int peer);

private:
    int transfer_channel_ = 0;
    TransferMode transfer_mode_ = TransferMode::Reliable;
    bool refuse_connections_ = false;
    std::vector<PeerEvent> events_;
};

std::uint32_t generate_unique_id();

class OfflinePeer final : public Peer {
public:
    void set_target_peer(int /*peer*/) override {}
    [[nodiscard]] int packet_peer() const override { return 0; }
    [[nodiscard]] TransferMode packet_mode() const override { return TransferMode::Reliable; }
    [[nodiscard]] int packet_channel() const override { return 0; }
    void disconnect_peer(int /*peer*/, bool /*force*/) override {}
    [[nodiscard]] bool is_server() const override { return true; }
    void poll() override {}
    void close() override {}
    [[nodiscard]] int unique_id() const override { return kTargetPeerServer; }
    [[nodiscard]] ConnectionStatus connection_status() const override {
        return ConnectionStatus::Connected;
    }
    [[nodiscard]] int available_packet_count() const override { return 0; }
    Result<std::span<const std::uint8_t>> get_packet() override;
    Result<void> put_packet(std::span<const std::uint8_t> packet) override;
    [[nodiscard]] int max_packet_size() const override { return 0; }
};

}
