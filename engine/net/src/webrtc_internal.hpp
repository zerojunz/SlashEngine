#pragma once

#include "slash/net/webrtc.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// What the WebRTC backends (native, and the browser's) share with the classes in webrtc.hpp.
namespace slash::net {

// Sends and closes a data channel's messages for the connection it belongs to.
class DataChannelBackend {
public:
    DataChannelBackend() = default;
    DataChannelBackend(const DataChannelBackend&) = delete;
    DataChannelBackend& operator=(const DataChannelBackend&) = delete;
    virtual ~DataChannelBackend() = default;
    virtual Result<void> send_message(WebRtcDataChannel::State& channel,
                                      std::span<const std::uint8_t> message, bool text) = 0;
    virtual void close_channel(WebRtcDataChannel::State& channel) = 0;
    [[nodiscard]] virtual std::size_t
    buffered_amount(const WebRtcDataChannel::State& channel) const = 0;
};

// The largest message a data channel sends or takes, as the SDP's max-message-size says.
inline constexpr std::size_t kMaxDataChannelMessage = 262144;

struct WebRtcDataChannel::State {
    std::string label;
    std::string protocol;
    int id = -1;
    bool ordered = true;
    int max_packet_life_time = -1;
    int max_retransmits = -1;
    bool negotiated = false;
    ReadyState ready = ReadyState::Connecting;
    WriteMode write_mode = WriteMode::Binary;

    struct Message {
        std::vector<std::uint8_t> bytes;
        bool text = false;
    };
    std::deque<Message> incoming;
    Message current;
    // The connection's, while it lasts.
    DataChannelBackend* backend = nullptr;
    // A backend's own handle for the channel (the browser's).
    int handle = 0;

    void receive(std::vector<std::uint8_t> bytes, bool text) {
        incoming.push_back(Message{std::move(bytes), text});
    }
};

// What a WebRtcPeerConnection does, on each backend.
struct WebRtcPeerConnection::Impl {
    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    virtual ~Impl() = default;

    virtual Result<void> initialize(const WebRtcConfiguration& configuration) = 0;
    virtual Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view label, const DataChannelOptions& options) = 0;
    virtual Result<void> create_offer() = 0;
    virtual Result<void> set_local_description(std::string_view type, std::string_view sdp) = 0;
    virtual Result<void> set_remote_description(std::string_view type, std::string_view sdp) = 0;
    virtual Result<void> add_ice_candidate(std::string_view media, int index,
                                           std::string_view name) = 0;
    virtual void poll() = 0;
    virtual void close() = 0;
    [[nodiscard]] virtual ConnectionState connection_state() const = 0;
    [[nodiscard]] virtual GatheringState gathering_state() const = 0;
    [[nodiscard]] virtual SignalingState signaling_state() const = 0;

    SessionDescriptionCallback on_session_description;
    IceCandidateCallback on_ice_candidate;
    DataChannelCallback on_data_channel;
};

// This build's backend: native, the browser's, or one that fails every call.
std::unique_ptr<WebRtcPeerConnection::Impl> make_webrtc_backend();

// Checks a channel's options as RTCPeerConnection.createDataChannel does.
Result<void> check_data_channel_options(std::string_view label, const DataChannelOptions& options);

} // namespace slash::net
