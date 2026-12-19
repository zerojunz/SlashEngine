#pragma once

#include "slash/net/peer.hpp"
#include "slash/net/websocket.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace slash::net {

bool webrtc_supported();

struct IceServer {
    std::vector<std::string> urls;
    std::string username;
    std::string credential;
};

struct WebRtcConfiguration {
    std::vector<IceServer> ice_servers;
};

struct DataChannelOptions {
    bool ordered = true;
    int max_packet_life_time = -1;
    int max_retransmits = -1;
    std::string protocol;
    bool negotiated = false;
    int id = -1;
};

class WebRtcDataChannel {
public:
    enum class ReadyState : std::uint8_t { Connecting, Open, Closing, Closed };

    struct State;
    explicit WebRtcDataChannel(std::shared_ptr<State> state);
    ~WebRtcDataChannel();
    WebRtcDataChannel(const WebRtcDataChannel&) = delete;
    WebRtcDataChannel& operator=(const WebRtcDataChannel&) = delete;

    [[nodiscard]] ReadyState ready_state() const;
    [[nodiscard]] std::string label() const;
    [[nodiscard]] std::string protocol() const;
    [[nodiscard]] int id() const;
    [[nodiscard]] bool is_ordered() const;
    [[nodiscard]] int max_packet_life_time() const;
    [[nodiscard]] int max_retransmits() const;
    [[nodiscard]] bool is_negotiated() const;

    void set_write_mode(WriteMode mode);
    [[nodiscard]] WriteMode write_mode() const;
    Result<void> put_packet(std::span<const std::uint8_t> message);
    [[nodiscard]] int available_packet_count() const;
    Result<std::span<const std::uint8_t>> get_packet();
    [[nodiscard]] bool was_string_packet() const;
    [[nodiscard]] std::size_t buffered_amount() const;
    void close();

private:
    friend class WebRtcPeerConnection;
    std::shared_ptr<State> state_;
};

class WebRtcPeerConnection {
public:
    enum class ConnectionState : std::uint8_t {
        New,
        Connecting,
        Connected,
        Disconnected,
        Failed,
        Closed
    };
    enum class GatheringState : std::uint8_t { New, Gathering, Complete };
    enum class SignalingState : std::uint8_t {
        Stable,
        HaveLocalOffer,
        HaveRemoteOffer,
        HaveLocalPranswer,
        HaveRemotePranswer,
        Closed
    };

    using SessionDescriptionCallback =
        std::function<void(const std::string& type, const std::string& sdp)>;
    using IceCandidateCallback =
        std::function<void(const std::string& media, int index, const std::string& name)>;
    using DataChannelCallback = std::function<void(std::shared_ptr<WebRtcDataChannel> channel)>;

    WebRtcPeerConnection();
    ~WebRtcPeerConnection();
    WebRtcPeerConnection(const WebRtcPeerConnection&) = delete;
    WebRtcPeerConnection& operator=(const WebRtcPeerConnection&) = delete;

    Result<void> initialize(const WebRtcConfiguration& configuration = {});
    Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view label, const DataChannelOptions& options = {});
    Result<void> create_offer();
    Result<void> set_local_description(std::string_view type, std::string_view sdp);
    Result<void> set_remote_description(std::string_view type, std::string_view sdp);
    Result<void> add_ice_candidate(std::string_view media, int index, std::string_view name);
    void poll();
    void close();

    [[nodiscard]] ConnectionState connection_state() const;
    [[nodiscard]] GatheringState gathering_state() const;
    [[nodiscard]] SignalingState signaling_state() const;

    void set_on_session_description(SessionDescriptionCallback callback);
    void set_on_ice_candidate(IceCandidateCallback callback);
    void set_on_data_channel(DataChannelCallback callback);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

class WebRtcMultiplayerPeer final : public Peer {
public:
    WebRtcMultiplayerPeer();
    ~WebRtcMultiplayerPeer() override;

    Result<void> create_server(std::vector<TransferMode> channels = {});
    Result<void> create_client(int peer_id, std::vector<TransferMode> channels = {});
    Result<void> create_mesh(int peer_id, std::vector<TransferMode> channels = {});

    Result<void> add_peer(std::shared_ptr<WebRtcPeerConnection> connection, int peer_id,
                          int unreliable_lifetime = 1);
    void remove_peer(int peer_id);
    [[nodiscard]] bool has_peer(int peer_id) const;
    [[nodiscard]] std::shared_ptr<WebRtcPeerConnection> peer_connection(int peer_id) const;
    [[nodiscard]] std::vector<int> connected_peers() const;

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
