#include "slash/net/webrtc.hpp"

#include "webrtc_internal.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <utility>

namespace slash::net {

// --- WebRtcDataChannel ---

WebRtcDataChannel::WebRtcDataChannel(std::shared_ptr<State> state) : state_(std::move(state)) {}

WebRtcDataChannel::~WebRtcDataChannel() = default;

WebRtcDataChannel::ReadyState WebRtcDataChannel::ready_state() const {
    return state_->ready;
}
std::string WebRtcDataChannel::label() const {
    return state_->label;
}
std::string WebRtcDataChannel::protocol() const {
    return state_->protocol;
}
int WebRtcDataChannel::id() const {
    return state_->id;
}
bool WebRtcDataChannel::is_ordered() const {
    return state_->ordered;
}
int WebRtcDataChannel::max_packet_life_time() const {
    return state_->max_packet_life_time;
}
int WebRtcDataChannel::max_retransmits() const {
    return state_->max_retransmits;
}
bool WebRtcDataChannel::is_negotiated() const {
    return state_->negotiated;
}
void WebRtcDataChannel::set_write_mode(WriteMode mode) {
    state_->write_mode = mode;
}
WriteMode WebRtcDataChannel::write_mode() const {
    return state_->write_mode;
}

Result<void> WebRtcDataChannel::put_packet(std::span<const std::uint8_t> message) {
    if (state_->ready != ReadyState::Open || state_->backend == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "the data channel isn't open");
    }
    if (message.size() > kMaxDataChannelMessage) {
        return make_error(ErrorCode::InvalidArgument,
                          "a data channel message is at most 262144 bytes");
    }
    return state_->backend->send_message(*state_, message, state_->write_mode == WriteMode::Text);
}

int WebRtcDataChannel::available_packet_count() const {
    return static_cast<int>(state_->incoming.size());
}

Result<std::span<const std::uint8_t>> WebRtcDataChannel::get_packet() {
    if (state_->incoming.empty()) {
        return make_error(ErrorCode::NotFound, "no packet waits");
    }
    state_->current = std::move(state_->incoming.front());
    state_->incoming.pop_front();
    return std::span<const std::uint8_t>(state_->current.bytes);
}

bool WebRtcDataChannel::was_string_packet() const {
    return state_->current.text;
}

std::size_t WebRtcDataChannel::buffered_amount() const {
    return state_->backend != nullptr ? state_->backend->buffered_amount(*state_) : 0;
}

void WebRtcDataChannel::close() {
    if (state_->ready == ReadyState::Closing || state_->ready == ReadyState::Closed) {
        return;
    }
    if (state_->backend == nullptr) {
        state_->ready = ReadyState::Closed;
        return;
    }
    state_->backend->close_channel(*state_);
}

Result<void> check_data_channel_options(std::string_view label, const DataChannelOptions& options) {
    if (label.size() > 65535 || options.protocol.size() > 65535) {
        return make_error(ErrorCode::InvalidArgument,
                          "a data channel's label and protocol are at most 65535 bytes");
    }
    if (options.max_packet_life_time >= 0 && options.max_retransmits >= 0) {
        return make_error(ErrorCode::InvalidArgument,
                          "a data channel limits its packets' life time or their retransmits, "
                          "not both");
    }
    if (options.negotiated && (options.id < 0 || options.id > 65534)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a negotiated data channel needs an id from 0 to 65534");
    }
    return {};
}

// --- WebRtcPeerConnection ---

WebRtcPeerConnection::WebRtcPeerConnection() : impl_(make_webrtc_backend()) {}

WebRtcPeerConnection::~WebRtcPeerConnection() {
    if (impl_) {
        impl_->close();
    }
}

Result<void> WebRtcPeerConnection::initialize(const WebRtcConfiguration& configuration) {
    return impl_->initialize(configuration);
}

Result<std::shared_ptr<WebRtcDataChannel>>
WebRtcPeerConnection::create_data_channel(std::string_view label,
                                          const DataChannelOptions& options) {
    if (auto checked = check_data_channel_options(label, options); !checked) {
        return checked.error();
    }
    return impl_->create_data_channel(label, options);
}

Result<void> WebRtcPeerConnection::create_offer() {
    return impl_->create_offer();
}

Result<void> WebRtcPeerConnection::set_local_description(std::string_view type,
                                                         std::string_view sdp) {
    if (type != "offer" && type != "answer") {
        return make_error(ErrorCode::InvalidArgument, "a description is an offer or an answer");
    }
    return impl_->set_local_description(type, sdp);
}

Result<void> WebRtcPeerConnection::set_remote_description(std::string_view type,
                                                          std::string_view sdp) {
    if (type != "offer" && type != "answer") {
        return make_error(ErrorCode::InvalidArgument, "a description is an offer or an answer");
    }
    return impl_->set_remote_description(type, sdp);
}

Result<void> WebRtcPeerConnection::add_ice_candidate(std::string_view media, int index,
                                                     std::string_view name) {
    return impl_->add_ice_candidate(media, index, name);
}

void WebRtcPeerConnection::poll() {
    impl_->poll();
}
void WebRtcPeerConnection::close() {
    impl_->close();
}

WebRtcPeerConnection::ConnectionState WebRtcPeerConnection::connection_state() const {
    return impl_->connection_state();
}
WebRtcPeerConnection::GatheringState WebRtcPeerConnection::gathering_state() const {
    return impl_->gathering_state();
}
WebRtcPeerConnection::SignalingState WebRtcPeerConnection::signaling_state() const {
    return impl_->signaling_state();
}

void WebRtcPeerConnection::set_on_session_description(SessionDescriptionCallback callback) {
    impl_->on_session_description = std::move(callback);
}
void WebRtcPeerConnection::set_on_ice_candidate(IceCandidateCallback callback) {
    impl_->on_ice_candidate = std::move(callback);
}
void WebRtcPeerConnection::set_on_data_channel(DataChannelCallback callback) {
    impl_->on_data_channel = std::move(callback);
}

// --- WebRtcMultiplayerPeer ---

namespace {

// The three channels each peer has before the game's own: reliable, unreliable in order, and
// unreliable.
constexpr std::size_t kReservedChannels = 3;

} // namespace

struct WebRtcMultiplayerPeer::State {
    enum class Mode : std::uint8_t { None, Server, Client, Mesh };

    struct Remote {
        std::shared_ptr<WebRtcPeerConnection> connection;
        std::vector<std::shared_ptr<WebRtcDataChannel>> channels;
        bool connected = false;
    };
    struct Packet {
        int from = 0;
        int channel = 0;
        TransferMode mode = TransferMode::Reliable;
        std::vector<std::uint8_t> bytes;
    };

    Mode mode = Mode::None;
    int id = 0;
    std::vector<TransferMode> channels;
    int target = kTargetPeerBroadcast;
    bool connected = false;   // a client: once the server is
    bool server_lost = false; // a client: the server's connection is gone
    std::map<int, Remote> peers;
    std::deque<Packet> packets;
    Packet current;

    [[nodiscard]] TransferMode channel_mode(std::size_t index) const {
        switch (index) {
        case 0:
            return TransferMode::Reliable;
        case 1:
            return TransferMode::UnreliableOrdered;
        case 2:
            return TransferMode::Unreliable;
        default:
            return channels.at(index - kReservedChannels);
        }
    }
};

WebRtcMultiplayerPeer::WebRtcMultiplayerPeer() : state_(std::make_unique<State>()) {}

WebRtcMultiplayerPeer::~WebRtcMultiplayerPeer() {
    close();
}

Result<void> WebRtcMultiplayerPeer::create_server(std::vector<TransferMode> channels) {
    close();
    state_->mode = State::Mode::Server;
    state_->id = kTargetPeerServer;
    state_->channels = std::move(channels);
    return {};
}

Result<void> WebRtcMultiplayerPeer::create_client(int peer_id, std::vector<TransferMode> channels) {
    if (peer_id < 2) {
        return make_error(ErrorCode::InvalidArgument, "a client's ID is above 1");
    }
    close();
    state_->mode = State::Mode::Client;
    state_->id = peer_id;
    state_->channels = std::move(channels);
    return {};
}

Result<void> WebRtcMultiplayerPeer::create_mesh(int peer_id, std::vector<TransferMode> channels) {
    if (peer_id < 1) {
        return make_error(ErrorCode::InvalidArgument, "a mesh peer's ID is 1 or above");
    }
    close();
    state_->mode = State::Mode::Mesh;
    state_->id = peer_id;
    state_->channels = std::move(channels);
    return {};
}

Result<void> WebRtcMultiplayerPeer::add_peer(std::shared_ptr<WebRtcPeerConnection> connection,
                                             int peer_id, int unreliable_lifetime) {
    if (state_->mode == State::Mode::None) {
        return make_error(ErrorCode::InvalidArgument,
                          "create a server, client or mesh before adding peers");
    }
    if (!connection) {
        return make_error(ErrorCode::InvalidArgument, "add_peer needs a connection");
    }
    if (peer_id < 1 || peer_id == state_->id || state_->peers.contains(peer_id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "peer " + std::to_string(peer_id) + " can't be added");
    }
    if (state_->mode == State::Mode::Client && peer_id != kTargetPeerServer) {
        return make_error(ErrorCode::InvalidArgument, "a client adds only the server, peer 1");
    }
    if (is_refusing_new_connections()) {
        return make_error(ErrorCode::InvalidArgument, "new connections are refused");
    }
    State::Remote remote;
    remote.connection = std::move(connection);
    const std::size_t count = kReservedChannels + state_->channels.size();
    for (std::size_t i = 0; i < count; ++i) {
        const TransferMode mode = state_->channel_mode(i);
        DataChannelOptions options;
        options.negotiated = true;
        options.id = static_cast<int>(i) + 1;
        options.ordered = mode != TransferMode::Unreliable;
        if (mode != TransferMode::Reliable) {
            options.max_packet_life_time = std::max(unreliable_lifetime, 0);
        }
        std::string label;
        if (i == 0) {
            label = "reliable";
        } else if (i == 1) {
            label = "ordered";
        } else if (i == 2) {
            label = "unreliable";
        } else {
            label = "channel_" + std::to_string(i - kReservedChannels + 1);
        }
        auto made = remote.connection->create_data_channel(label, options);
        if (!made) {
            return made.error();
        }
        remote.channels.push_back(std::move(made).value());
    }
    state_->peers.emplace(peer_id, std::move(remote));
    return {};
}

void WebRtcMultiplayerPeer::remove_peer(int peer_id) {
    const auto found = state_->peers.find(peer_id);
    if (found == state_->peers.end()) {
        return;
    }
    const bool was_connected = found->second.connected;
    found->second.connection->close();
    state_->peers.erase(found);
    if (was_connected) {
        peer_disconnected(peer_id);
    }
    if (state_->mode == State::Mode::Client && peer_id == kTargetPeerServer) {
        state_->connected = false;
        state_->server_lost = true;
    }
}

bool WebRtcMultiplayerPeer::has_peer(int peer_id) const {
    return state_->peers.contains(peer_id);
}

std::shared_ptr<WebRtcPeerConnection> WebRtcMultiplayerPeer::peer_connection(int peer_id) const {
    const auto found = state_->peers.find(peer_id);
    return found != state_->peers.end() ? found->second.connection : nullptr;
}

std::vector<int> WebRtcMultiplayerPeer::connected_peers() const {
    std::vector<int> ids;
    for (const auto& [id, remote] : state_->peers) {
        if (remote.connected) {
            ids.push_back(id);
        }
    }
    return ids;
}

void WebRtcMultiplayerPeer::set_target_peer(int peer) {
    state_->target = peer;
}

int WebRtcMultiplayerPeer::packet_peer() const {
    return state_->packets.empty() ? 0 : state_->packets.front().from;
}

TransferMode WebRtcMultiplayerPeer::packet_mode() const {
    return state_->packets.empty() ? TransferMode::Reliable : state_->packets.front().mode;
}

int WebRtcMultiplayerPeer::packet_channel() const {
    return state_->packets.empty() ? 0 : state_->packets.front().channel;
}

void WebRtcMultiplayerPeer::disconnect_peer(int peer, bool /*force*/) {
    remove_peer(peer);
}

bool WebRtcMultiplayerPeer::is_server() const {
    return state_->id == kTargetPeerServer;
}

bool WebRtcMultiplayerPeer::is_server_relay_supported() const {
    return state_->mode == State::Mode::Server || state_->mode == State::Mode::Client;
}

void WebRtcMultiplayerPeer::poll() {
    std::vector<int> gone;
    for (auto& [id, remote] : state_->peers) {
        remote.connection->poll();
        const auto status = remote.connection->connection_state();
        bool lost =
            status == WebRtcPeerConnection::ConnectionState::Failed ||
            status == WebRtcPeerConnection::ConnectionState::Closed ||
            (remote.connected && status == WebRtcPeerConnection::ConnectionState::Disconnected);
        bool open = true;
        for (const auto& channel : remote.channels) {
            const auto ready = channel->ready_state();
            open = open && ready == WebRtcDataChannel::ReadyState::Open;
            lost = lost || (remote.connected && ready != WebRtcDataChannel::ReadyState::Open);
        }
        if (lost) {
            gone.push_back(id);
            continue;
        }
        if (!remote.connected && open) {
            remote.connected = true;
            if (state_->mode == State::Mode::Client) {
                state_->connected = true;
            }
            peer_connected(id);
        }
        for (std::size_t i = 0; i < remote.channels.size(); ++i) {
            WebRtcDataChannel& channel = *remote.channels[i];
            while (channel.available_packet_count() > 0) {
                auto packet = channel.get_packet();
                if (!packet) {
                    break;
                }
                State::Packet taken;
                taken.from = id;
                taken.channel =
                    i < kReservedChannels ? 0 : static_cast<int>(i - kReservedChannels) + 1;
                taken.mode = state_->channel_mode(i);
                taken.bytes.assign(packet.value().begin(), packet.value().end());
                state_->packets.push_back(std::move(taken));
            }
        }
    }
    for (const int id : gone) {
        remove_peer(id);
    }
}

void WebRtcMultiplayerPeer::close() {
    for (auto& [id, remote] : state_->peers) {
        remote.connection->close();
    }
    state_->peers.clear();
    state_->packets.clear();
    state_->mode = State::Mode::None;
    state_->id = 0;
    state_->connected = false;
    state_->server_lost = false;
    state_->target = kTargetPeerBroadcast;
}

int WebRtcMultiplayerPeer::unique_id() const {
    return state_->id;
}

ConnectionStatus WebRtcMultiplayerPeer::connection_status() const {
    switch (state_->mode) {
    case State::Mode::None:
        return ConnectionStatus::Disconnected;
    case State::Mode::Client:
        if (state_->server_lost) {
            return ConnectionStatus::Disconnected;
        }
        return state_->connected ? ConnectionStatus::Connected : ConnectionStatus::Connecting;
    default:
        return ConnectionStatus::Connected;
    }
}

int WebRtcMultiplayerPeer::available_packet_count() const {
    return static_cast<int>(state_->packets.size());
}

Result<std::span<const std::uint8_t>> WebRtcMultiplayerPeer::get_packet() {
    if (state_->packets.empty()) {
        return make_error(ErrorCode::NotFound, "no packet waits");
    }
    state_->current = std::move(state_->packets.front());
    state_->packets.pop_front();
    return std::span<const std::uint8_t>(state_->current.bytes);
}

Result<void> WebRtcMultiplayerPeer::put_packet(std::span<const std::uint8_t> packet) {
    if (connection_status() != ConnectionStatus::Connected) {
        return make_error(ErrorCode::InvalidArgument, "the peer isn't connected");
    }
    const int channel = transfer_channel();
    if (channel < 0 || static_cast<std::size_t>(channel) > state_->channels.size()) {
        return make_error(ErrorCode::InvalidArgument,
                          "transfer channel " + std::to_string(channel) + " isn't set up");
    }
    std::size_t index = 0;
    if (channel > 0) {
        index = kReservedChannels + static_cast<std::size_t>(channel) - 1;
    } else if (transfer_mode() == TransferMode::UnreliableOrdered) {
        index = 1;
    } else if (transfer_mode() == TransferMode::Unreliable) {
        index = 2;
    }
    const int target = state_->mode == State::Mode::Client ? kTargetPeerServer : state_->target;
    if (target > 0) {
        const auto found = state_->peers.find(target);
        if (found == state_->peers.end() || !found->second.connected) {
            return make_error(ErrorCode::InvalidArgument,
                              "peer " + std::to_string(target) + " isn't connected");
        }
        return found->second.channels.at(index)->put_packet(packet);
    }
    for (auto& [id, remote] : state_->peers) {
        if (remote.connected && id != -target) {
            if (auto sent = remote.channels.at(index)->put_packet(packet); !sent) {
                return sent;
            }
        }
    }
    return {};
}

int WebRtcMultiplayerPeer::max_packet_size() const {
    return static_cast<int>(kMaxDataChannelMessage);
}

} // namespace slash::net
