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

// WebRTC: peer-to-peer connections between games, which reach each other through NATs and carry
// data channels. Natively, ICE with STUN, DTLS by Mbed TLS and SCTP by usrsctp; on the web, the
// browser's RTCPeerConnection. Games pass the offers, answers and candidates between peers over a
// signaling channel of their own (a WebSocket server, say). Data channels only: no audio or video.
namespace slash::net {

// Whether this build has WebRTC: every platform.
bool webrtc_supported();

// A STUN or TURN server, as RTCIceServer: URLs such as "stun:stun.example.com:3478". Native peers
// use STUN servers only and skip TURN ones (browsers use both).
struct IceServer {
    std::vector<std::string> urls;
    std::string username;
    std::string credential;
};

// What a connection starts with, as RTCConfiguration.
struct WebRtcConfiguration {
    std::vector<IceServer> ice_servers;
};

// How a data channel travels, as RTCDataChannelInit. A channel retransmits lost messages forever
// unless max_packet_life_time (milliseconds) or max_retransmits limits it, not both. A negotiated
// channel is made on both sides with the same id instead of being announced in band.
struct DataChannelOptions {
    bool ordered = true;
    int max_packet_life_time = -1;
    int max_retransmits = -1;
    std::string protocol;
    bool negotiated = false;
    int id = -1;
};

// One data channel of a WebRtcPeerConnection, as WebRTCDataChannel. Messages arrive as the
// connection's poll() takes them in and wait in order until get_packet() takes them.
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
    // The SCTP stream it travels on, -1 until the connection knows which.
    [[nodiscard]] int id() const;
    [[nodiscard]] bool is_ordered() const;
    [[nodiscard]] int max_packet_life_time() const;
    [[nodiscard]] int max_retransmits() const;
    [[nodiscard]] bool is_negotiated() const;

    // Whether put_packet sends text or bytes (bytes by default).
    void set_write_mode(WriteMode mode);
    [[nodiscard]] WriteMode write_mode() const;
    // Sends a message; fails unless the channel is open.
    Result<void> put_packet(std::span<const std::uint8_t> message);
    [[nodiscard]] int available_packet_count() const;
    // The next message, which stays valid until the next get_packet() or the connection's poll().
    Result<std::span<const std::uint8_t>> get_packet();
    // Whether the message get_packet() last returned was text.
    [[nodiscard]] bool was_string_packet() const;
    // Bytes waiting to be sent.
    [[nodiscard]] std::size_t buffered_amount() const;
    // Closes the channel on both sides.
    void close();

private:
    friend class WebRtcPeerConnection;
    std::shared_ptr<State> state_;
};

// A connection to one other peer, as WebRTCPeerConnection. The peer that offers makes its data
// channels, calls create_offer(), and passes the offer it gets to the other side, which answers by
// itself once it sets it as its remote description; each side sets what it made as its local
// description and passes its ICE candidates as they come. poll() does the work and calls the
// callbacks.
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

    // A description this side made ("offer" or "answer"), to set as its local description and
    // pass to the other side.
    using SessionDescriptionCallback =
        std::function<void(const std::string& type, const std::string& sdp)>;
    // A candidate this side found, for the other side's add_ice_candidate.
    using IceCandidateCallback =
        std::function<void(const std::string& media, int index, const std::string& name)>;
    // A channel the other side made (not a negotiated one).
    using DataChannelCallback = std::function<void(std::shared_ptr<WebRtcDataChannel> channel)>;

    WebRtcPeerConnection();
    ~WebRtcPeerConnection();
    WebRtcPeerConnection(const WebRtcPeerConnection&) = delete;
    WebRtcPeerConnection& operator=(const WebRtcPeerConnection&) = delete;

    // Starts (again) with a configuration; a connection starts with none when first used.
    Result<void> initialize(const WebRtcConfiguration& configuration = {});
    // Makes a data channel, before create_offer() (or before answering, for a negotiated one).
    Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view label, const DataChannelOptions& options = {});
    // Makes an offer, which the next poll() hands to the session description callback.
    Result<void> create_offer();
    Result<void> set_local_description(std::string_view type, std::string_view sdp);
    // Takes the other side's offer (then makes an answer, as create_offer() does) or answer.
    Result<void> set_remote_description(std::string_view type, std::string_view sdp);
    // Takes one of the other side's candidates: its media ("0"), media index (0) and the line
    // ("candidate:...").
    Result<void> add_ice_candidate(std::string_view media, int index, std::string_view name);
    // Sends and receives, and calls the callbacks; call it once a frame or tick.
    void poll();
    // Closes the connection and its channels.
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

// A Peer over WebRTC, as WebRTCMultiplayerPeer: each other peer is a WebRtcPeerConnection the game
// signals itself, with negotiated channels for each transfer mode. As a server or a client, the
// server relays between clients; in a mesh, every peer connects to every other.
class WebRtcMultiplayerPeer final : public Peer {
public:
    WebRtcMultiplayerPeer();
    ~WebRtcMultiplayerPeer() override;

    // Starts as the server (peer 1), a client with an ID (above 1), or a peer of a mesh. Channels
    // past the three built-in ones carry transfer channels 1 and up, each with its transfer mode.
    Result<void> create_server(std::vector<TransferMode> channels = {});
    Result<void> create_client(int peer_id, std::vector<TransferMode> channels = {});
    Result<void> create_mesh(int peer_id, std::vector<TransferMode> channels = {});

    // Adds a connection to a peer, before it offers or answers: makes its negotiated channels,
    // the unreliable ones giving up on a message after unreliable_lifetime milliseconds. The peer
    // counts as connected once they all open. A client adds only peer 1.
    Result<void> add_peer(std::shared_ptr<WebRtcPeerConnection> connection, int peer_id,
                          int unreliable_lifetime = 1);
    void remove_peer(int peer_id);
    [[nodiscard]] bool has_peer(int peer_id) const;
    [[nodiscard]] std::shared_ptr<WebRtcPeerConnection> peer_connection(int peer_id) const;
    // The connected peers' IDs.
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

} // namespace slash::net
