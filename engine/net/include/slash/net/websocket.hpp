#pragma once

#include "slash/net/peer.hpp"
#include "slash/net/tls.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::net {

bool websocket_server_supported();

enum class WebSocketState : std::uint8_t { Connecting, Open, Closing, Closed };

enum class WriteMode : std::uint8_t { Text, Binary };

class WebSocketPeer {
public:
    WebSocketPeer();
    ~WebSocketPeer();
    WebSocketPeer(const WebSocketPeer&) = delete;
    WebSocketPeer& operator=(const WebSocketPeer&) = delete;

    Result<void> connect_to_url(std::string_view url, const TlsOptions& tls = {});
    void poll();
    [[nodiscard]] WebSocketState ready_state() const;

    Result<void> send(std::span<const std::uint8_t> message, WriteMode mode = WriteMode::Binary);
    Result<void> send_text(std::string_view text);
    Result<void> put_packet(std::span<const std::uint8_t> message);
    [[nodiscard]] int available_packet_count() const;
    Result<std::span<const std::uint8_t>> get_packet();
    [[nodiscard]] bool was_string_packet() const;
    [[nodiscard]] int current_outbound_buffered_amount() const;

    void close(int code = 1000, std::string_view reason = {});
    [[nodiscard]] int close_code() const;
    [[nodiscard]] const std::string& close_reason() const;
    [[nodiscard]] const std::string& requested_url() const;
    [[nodiscard]] const std::string& selected_protocol() const;

    void set_supported_protocols(std::vector<std::string> protocols);
    [[nodiscard]] const std::vector<std::string>& supported_protocols() const;
    void set_handshake_headers(std::vector<std::string> headers);
    [[nodiscard]] const std::vector<std::string>& handshake_headers() const;
    void set_inbound_buffer_size(int bytes);
    [[nodiscard]] int inbound_buffer_size() const;
    void set_outbound_buffer_size(int bytes);
    [[nodiscard]] int outbound_buffer_size() const;
    void set_max_queued_packets(int count);
    [[nodiscard]] int max_queued_packets() const;
    void set_heartbeat_interval(double seconds);

    struct State;

private:
    friend class WebSocketMultiplayerPeer;
    std::unique_ptr<State> state_;
};

class WebSocketMultiplayerPeer final : public Peer {
public:
    WebSocketMultiplayerPeer();
    ~WebSocketMultiplayerPeer() override;

    Result<void> create_server(int port, std::string_view bind_address = "*",
                               std::optional<TlsOptions> tls = std::nullopt);
    Result<void> create_client(std::string_view url, const TlsOptions& tls = {});
    [[nodiscard]] int local_port() const;
    [[nodiscard]] WebSocketPeer* peer(int id) const;

    void set_handshake_timeout(double seconds);
    void set_supported_protocols(std::vector<std::string> protocols);
    void set_handshake_headers(std::vector<std::string> headers);
    void set_inbound_buffer_size(int bytes);
    void set_outbound_buffer_size(int bytes);
    void set_max_queued_packets(int count);

    void set_target_peer(int peer) override;
    [[nodiscard]] int packet_peer() const override;
    [[nodiscard]] TransferMode packet_mode() const override { return TransferMode::Reliable; }
    [[nodiscard]] int packet_channel() const override { return 0; }
    void disconnect_peer(int peer, bool force = false) override;
    [[nodiscard]] bool is_server() const override;
    [[nodiscard]] bool is_server_relay_supported() const override { return true; }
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
