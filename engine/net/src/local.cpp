#include "slash/net/local.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace slash::net {

namespace {

enum class Kind : std::uint8_t { Packet, Hello, Welcome, Goodbye };

struct Message {
    Kind kind = Kind::Packet;
    int from = 0;
    TransferMode mode = TransferMode::Reliable;
    int channel = 0;
    std::vector<std::uint8_t> bytes{}; // NOLINT(readability-redundant-member-init)
    int wait = 0;                      // polls of the receiver left before it arrives
};

struct Ports {
    std::mutex mutex;
    std::map<int, std::shared_ptr<LocalNetwork>> networks;
};

Ports& ports() {
    static Ports instance;
    return instance;
}

} // namespace

struct LocalPeer::Inbox {
    std::deque<Message> travelling;
    std::deque<Message> arrived; // packets only
    std::vector<std::uint8_t> current;
    std::set<int> clients; // a server's connected clients
};

struct LocalNetwork::Impl {
    std::mutex mutex;
    LocalLink link;
    std::mt19937 random;
    std::map<int, LocalPeer*> peers;
    int next_id = 2;

    explicit Impl(const LocalLink& l) : link(l), random(l.seed) {}

    // Puts a message on its way to a peer; one that has gone is dropped.
    void send(int to, Message message) {
        const auto found = peers.find(to);
        if (found == peers.end()) {
            return;
        }
        if (message.kind == Kind::Packet && message.mode != TransferMode::Reliable &&
            link.loss > 0.0F) {
            std::uniform_real_distribution<float> chance(0.0F, 1.0F);
            if (chance(random) < link.loss) {
                return;
            }
        }
        message.wait = std::max(0, link.latency);
        found->second->inbox_->travelling.push_back(std::move(message));
    }
};

LocalNetwork::LocalNetwork(LocalLink link) : impl_(std::make_shared<Impl>(link)) {}

LocalNetwork::~LocalNetwork() = default;

Result<std::shared_ptr<LocalPeer>> LocalNetwork::host() {
    const std::scoped_lock lock(impl_->mutex);
    if (impl_->peers.contains(kTargetPeerServer)) {
        return make_error(ErrorCode::Conflict, "this local network has a server");
    }
    auto peer = std::make_shared<LocalPeer>(impl_, kTargetPeerServer);
    peer->status_ = ConnectionStatus::Connected;
    impl_->peers[kTargetPeerServer] = peer.get();
    return peer;
}

Result<std::shared_ptr<LocalPeer>> LocalNetwork::join(int id) {
    const std::scoped_lock lock(impl_->mutex);
    if (!impl_->peers.contains(kTargetPeerServer)) {
        return make_error(ErrorCode::NotFound, "this local network has no server to join");
    }
    if (id == 0) {
        while (impl_->peers.contains(impl_->next_id)) {
            ++impl_->next_id;
        }
        id = impl_->next_id++;
    } else if (id < 2 || impl_->peers.contains(id)) {
        return make_error(ErrorCode::InvalidArgument,
                          "a client's ID must be above 1 and not taken: " + std::to_string(id));
    }
    auto peer = std::make_shared<LocalPeer>(impl_, id);
    impl_->peers[id] = peer.get();
    impl_->send(kTargetPeerServer, {.kind = Kind::Hello, .from = id});
    return peer;
}

void LocalNetwork::set_link(const LocalLink& link) {
    const std::scoped_lock lock(impl_->mutex);
    impl_->link = link;
    impl_->random.seed(link.seed);
}

LocalLink LocalNetwork::link() const {
    const std::scoped_lock lock(impl_->mutex);
    return impl_->link;
}

bool LocalNetwork::has_server() const {
    const std::scoped_lock lock(impl_->mutex);
    return impl_->peers.contains(kTargetPeerServer);
}

Result<std::pair<int, std::shared_ptr<LocalNetwork>>> LocalNetwork::open(int port, LocalLink link) {
    Ports& all = ports();
    const std::scoped_lock lock(all.mutex);
    if (port == 0) {
        port = 1;
        while (all.networks.contains(port) && all.networks.at(port)->has_server()) {
            ++port;
        }
    }
    std::shared_ptr<LocalNetwork>& network = all.networks[port];
    if (network == nullptr) {
        network = std::make_shared<LocalNetwork>(link);
    } else if (network->has_server()) {
        return make_error(ErrorCode::Conflict,
                          "port " + std::to_string(port) + " already has a local server");
    } else {
        network->set_link(link);
    }
    return std::pair{port, network};
}

std::shared_ptr<LocalNetwork> LocalNetwork::find(int port) {
    Ports& all = ports();
    const std::scoped_lock lock(all.mutex);
    const auto found = all.networks.find(port);
    return found != all.networks.end() ? found->second : nullptr;
}

LocalPeer::LocalPeer(std::shared_ptr<LocalNetwork::Impl> network, int id)
    : network_(std::move(network)), id_(id), inbox_(std::make_unique<Inbox>()) {}

LocalPeer::~LocalPeer() {
    close();
}

int LocalPeer::packet_peer() const {
    const std::scoped_lock lock(network_->mutex);
    return inbox_->arrived.empty() ? 0 : inbox_->arrived.front().from;
}

TransferMode LocalPeer::packet_mode() const {
    const std::scoped_lock lock(network_->mutex);
    return inbox_->arrived.empty() ? TransferMode::Reliable : inbox_->arrived.front().mode;
}

int LocalPeer::packet_channel() const {
    const std::scoped_lock lock(network_->mutex);
    return inbox_->arrived.empty() ? 0 : inbox_->arrived.front().channel;
}

void LocalPeer::disconnect_peer(int peer, bool force) {
    if (!is_server()) {
        if (peer == kTargetPeerServer) {
            close();
        }
        return;
    }
    bool dropped = false;
    {
        const std::scoped_lock lock(network_->mutex);
        if (inbox_->clients.erase(peer) > 0) {
            network_->send(peer, {.kind = Kind::Goodbye, .from = id_});
            dropped = true;
        }
    }
    if (dropped && !force) {
        peer_disconnected(peer);
    }
}

void LocalPeer::poll() {
    std::vector<PeerEvent> events;
    {
        const std::scoped_lock lock(network_->mutex);
        if (status_ == ConnectionStatus::Disconnected) {
            return;
        }
        std::deque<Message> waiting;
        for (Message& message : inbox_->travelling) {
            if (message.wait > 0) {
                --message.wait;
                waiting.push_back(std::move(message));
                continue;
            }
            switch (message.kind) {
            case Kind::Packet:
                if (is_server() ? inbox_->clients.contains(message.from)
                                : status_ == ConnectionStatus::Connected) {
                    inbox_->arrived.push_back(std::move(message));
                }
                break;
            case Kind::Hello:
                if (is_refusing_new_connections()) {
                    network_->send(message.from, {.kind = Kind::Goodbye, .from = id_});
                } else {
                    inbox_->clients.insert(message.from);
                    network_->send(message.from, {.kind = Kind::Welcome, .from = id_});
                    events.push_back({.kind = PeerEvent::Kind::Connected, .peer = message.from});
                }
                break;
            case Kind::Welcome:
                if (status_ == ConnectionStatus::Connecting) {
                    status_ = ConnectionStatus::Connected;
                    events.push_back(
                        {.kind = PeerEvent::Kind::Connected, .peer = kTargetPeerServer});
                }
                break;
            case Kind::Goodbye:
                if (is_server()) {
                    if (inbox_->clients.erase(message.from) > 0) {
                        events.push_back(
                            {.kind = PeerEvent::Kind::Disconnected, .peer = message.from});
                    }
                } else {
                    if (status_ == ConnectionStatus::Connected) {
                        events.push_back(
                            {.kind = PeerEvent::Kind::Disconnected, .peer = kTargetPeerServer});
                    }
                    status_ = ConnectionStatus::Disconnected;
                    network_->peers.erase(id_);
                    waiting.clear();
                    inbox_->arrived.clear();
                }
                break;
            }
            if (status_ == ConnectionStatus::Disconnected) {
                break;
            }
        }
        if (status_ != ConnectionStatus::Disconnected) {
            inbox_->travelling = std::move(waiting);
        } else {
            inbox_->travelling.clear();
        }
    }
    for (const PeerEvent& event : events) {
        if (event.kind == PeerEvent::Kind::Connected) {
            peer_connected(event.peer);
        } else {
            peer_disconnected(event.peer);
        }
    }
}

void LocalPeer::close() {
    const std::scoped_lock lock(network_->mutex);
    if (status_ == ConnectionStatus::Disconnected) {
        return;
    }
    if (is_server()) {
        for (const int client : inbox_->clients) {
            network_->send(client, {.kind = Kind::Goodbye, .from = id_});
        }
        inbox_->clients.clear();
    } else {
        network_->send(kTargetPeerServer, {.kind = Kind::Goodbye, .from = id_});
    }
    status_ = ConnectionStatus::Disconnected;
    network_->peers.erase(id_);
    inbox_->travelling.clear();
    inbox_->arrived.clear();
}

int LocalPeer::unique_id() const {
    return status_ == ConnectionStatus::Disconnected ? 0 : id_;
}

ConnectionStatus LocalPeer::connection_status() const {
    return status_;
}

int LocalPeer::available_packet_count() const {
    const std::scoped_lock lock(network_->mutex);
    return static_cast<int>(inbox_->arrived.size());
}

Result<std::span<const std::uint8_t>> LocalPeer::get_packet() {
    const std::scoped_lock lock(network_->mutex);
    if (inbox_->arrived.empty()) {
        return make_error(ErrorCode::NotFound, "no packet is waiting");
    }
    inbox_->current = std::move(inbox_->arrived.front().bytes);
    inbox_->arrived.pop_front();
    return std::span<const std::uint8_t>(inbox_->current);
}

Result<void> LocalPeer::put_packet(std::span<const std::uint8_t> packet) {
    const std::scoped_lock lock(network_->mutex);
    if (status_ != ConnectionStatus::Connected) {
        return make_error(ErrorCode::InvalidArgument, "the peer isn't connected");
    }
    if (std::cmp_greater(packet.size(), kMaxPacketSize)) {
        return make_error(ErrorCode::InvalidArgument, "the packet is too large");
    }
    const Message message{.kind = Kind::Packet,
                          .from = id_,
                          .mode = transfer_mode(),
                          .channel = transfer_channel(),
                          .bytes = {packet.begin(), packet.end()}};
    if (!is_server()) {
        network_->send(kTargetPeerServer, message);
        return {};
    }
    if (target_ > 0) {
        if (!inbox_->clients.contains(target_)) {
            return make_error(ErrorCode::NotFound,
                              "peer " + std::to_string(target_) + " isn't connected");
        }
        network_->send(target_, message);
        return {};
    }
    for (const int client : inbox_->clients) {
        if (target_ < 0 && client == -target_) {
            continue;
        }
        network_->send(client, message);
    }
    return {};
}

} // namespace slash::net
