// WebRTC on one machine: two connections signal each other through a mailbox, as a game's own
// signaling server would carry their offer, answer and candidates, then trade text and bytes on
// a channel one side announces and on a negotiated unreliable one; then three worlds whose
// multiplayer runs over WebRTC and relays a remote call between two clients through the server.
#include "slash/net/multiplayer.hpp"
#include "slash/net/webrtc.hpp"
#include "slash/world/component_registry.hpp"
#include "slash/world/components.hpp"
#include "slash/world/world.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace slash;

namespace {

// Polls until done says so, for up to five seconds.
bool poll_until(const std::function<void()>& poll, const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        poll();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

std::string text_of(std::span<const std::uint8_t> bytes) {
    return {bytes.begin(), bytes.end()};
}

std::span<const std::uint8_t> bytes_of(std::string_view text) {
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

int fail(const char* what) {
    std::printf("failed: %s\n", what);
    return 1;
}

const char* state_name(net::WebRtcPeerConnection::ConnectionState state) {
    using State = net::WebRtcPeerConnection::ConnectionState;
    switch (state) {
    case State::New:
        return "new";
    case State::Connecting:
        return "connecting";
    case State::Connected:
        return "connected";
    case State::Disconnected:
        return "disconnected";
    case State::Failed:
        return "failed";
    case State::Closed:
        break;
    }
    return "closed";
}

// What one side hands the other through the signaling server.
struct Letter {
    std::string kind; // "offer", "answer" or "candidate"
    std::string media;
    int index = 0;
    std::string body;
};

// Passes a connection's descriptions and candidates to the other side's mailbox.
void post_to(net::WebRtcPeerConnection& from, std::deque<Letter>& mailbox, int& candidates) {
    from.set_on_session_description(
        [&from, &mailbox](const std::string& type, const std::string& sdp) {
            (void)from.set_local_description(type, sdp);
            mailbox.push_back(Letter{type, {}, 0, sdp});
        });
    from.set_on_ice_candidate(
        [&mailbox, &candidates](const std::string& media, int index, const std::string& name) {
            mailbox.push_back(Letter{"candidate", media, index, name});
            ++candidates;
        });
}

// Reads a mailbox into a connection.
void read_mail(net::WebRtcPeerConnection& to, std::deque<Letter>& mailbox,
               std::vector<std::string>& log, const char* name) {
    while (!mailbox.empty()) {
        const Letter letter = mailbox.front();
        mailbox.pop_front();
        if (letter.kind == "candidate") {
            (void)to.add_ice_candidate(letter.media, letter.index, letter.body);
        } else {
            log.push_back(std::string("  ") + name + " takes the " + letter.kind);
            (void)to.set_remote_description(letter.kind, letter.body);
        }
    }
}

} // namespace

int main() {
    if (!net::webrtc_supported()) {
        return fail("this build has no WebRTC");
    }
    std::printf("Two connections signal through a mailbox:\n");
    net::WebRtcPeerConnection host;
    net::WebRtcPeerConnection guest;
    std::deque<Letter> to_host;
    std::deque<Letter> to_guest;
    int host_candidates = 0;
    int guest_candidates = 0;
    post_to(host, to_guest, host_candidates);
    post_to(guest, to_host, guest_candidates);
    std::shared_ptr<net::WebRtcDataChannel> announced;
    guest.set_on_data_channel([&announced](std::shared_ptr<net::WebRtcDataChannel> channel) {
        announced = std::move(channel);
    });

    net::DataChannelOptions chat_options;
    chat_options.protocol = "chat";
    auto chat = host.create_data_channel("lobby", chat_options).value();
    // Positions: negotiated on both sides as stream 5, unordered, never resent.
    net::DataChannelOptions fast;
    fast.negotiated = true;
    fast.id = 5;
    fast.ordered = false;
    fast.max_retransmits = 0;
    auto positions_host = host.create_data_channel("positions", fast).value();
    auto positions_guest = guest.create_data_channel("positions", fast).value();
    (void)host.create_offer();

    std::vector<std::string> log;
    const auto poll = [&] {
        host.poll();
        guest.poll();
        read_mail(guest, to_guest, log, "the guest");
        read_mail(host, to_host, log, "the host");
    };
    if (!poll_until(poll, [&] {
            return announced &&
                   announced->ready_state() == net::WebRtcDataChannel::ReadyState::Open &&
                   chat->ready_state() == net::WebRtcDataChannel::ReadyState::Open &&
                   positions_guest->ready_state() == net::WebRtcDataChannel::ReadyState::Open;
        })) {
        return fail("the connections didn't open their channels");
    }
    for (const std::string& line : log) {
        std::printf("%s\n", line.c_str());
    }
    std::printf("  both sides sent candidates: %s\n",
                host_candidates > 0 && guest_candidates > 0 ? "yes" : "no");
    std::printf("  host: %s, guest: %s\n", state_name(host.connection_state()),
                state_name(guest.connection_state()));
    std::printf("  the guest was handed the host's channel \"%s\", protocol \"%s\", %s\n",
                announced->label().c_str(), announced->protocol().c_str(),
                announced->is_ordered() ? "ordered" : "unordered");

    std::printf("\nText and bytes, each kept as what it was:\n");
    chat->set_write_mode(net::WriteMode::Text);
    (void)chat->put_packet(bytes_of("hello"));
    (void)announced->put_packet(bytes_of("hi"));
    (void)positions_guest->put_packet(bytes_of("x=4,y=2"));
    poll_until(poll, [&] {
        return announced->available_packet_count() == 1 && chat->available_packet_count() == 1 &&
               positions_host->available_packet_count() == 1;
    });
    const std::string hello = text_of(announced->get_packet().value());
    std::printf("  guest: \"%s\", as %s\n", hello.c_str(),
                announced->was_string_packet() ? "text" : "binary");
    const std::string hi = text_of(chat->get_packet().value());
    std::printf("  host: \"%s\", as %s\n", hi.c_str(),
                chat->was_string_packet() ? "text" : "binary");
    const std::string position = text_of(positions_host->get_packet().value());
    std::printf("  host: \"%s\" on \"positions\", stream %d\n", position.c_str(),
                positions_host->id());

    std::printf("\nThe host closes its channel, then the connection:\n");
    chat->close();
    poll_until(poll, [&] {
        return announced->ready_state() == net::WebRtcDataChannel::ReadyState::Closed;
    });
    std::printf("  guest's \"%s\": closed\n", announced->label().c_str());
    host.close();
    poll_until(poll, [&] {
        return positions_guest->ready_state() == net::WebRtcDataChannel::ReadyState::Closed;
    });
    std::printf("  host: %s; the guest's \"positions\": closed\n",
                state_name(host.connection_state()));

    std::printf("\nThree worlds play over WebRTC; alice's call reaches bob through the server:\n");
    world::ComponentRegistry components;
    world::register_builtin_components(components);
    const std::vector<std::string> names = {"the server", "alice", "bob"};
    std::vector<std::unique_ptr<world::World>> worlds;
    std::vector<std::string> heard;
    for (const std::string& name : names) {
        auto& w = *worlds.emplace_back(std::make_unique<world::World>(components));
        (void)w.create("table");
        net::install(w);
        net::multiplayer(w).add_rpc(
            "say", {.mode = net::RpcMode::AnyPeer},
            [&heard, &name](world::World& from, entt::entity, const json::Value& args) {
                const int sender = net::multiplayer(from).remote_sender_id();
                heard.push_back("  " + name + " heard \"" + args.as_string() + "\" from " +
                                (sender == 1 ? "the server" : "a client"));
            });
    }
    auto server = std::make_shared<net::WebRtcMultiplayerPeer>();
    (void)server->create_server();
    std::vector<std::shared_ptr<net::WebRtcPeerConnection>> connections;
    std::vector<std::deque<Letter>> mailboxes(4);
    std::vector<int> counts(4);
    for (int i = 1; i <= 2; ++i) {
        auto client = std::make_shared<net::WebRtcMultiplayerPeer>();
        (void)client->create_client(i + 1);
        auto on_server = std::make_shared<net::WebRtcPeerConnection>();
        auto on_client = std::make_shared<net::WebRtcPeerConnection>();
        const std::size_t box = static_cast<std::size_t>(i - 1) * 2;
        post_to(*on_server, mailboxes[box], counts[box]);
        post_to(*on_client, mailboxes[box + 1], counts[box + 1]);
        if (!server->add_peer(on_server, i + 1) || !client->add_peer(on_client, 1) ||
            !on_server->create_offer() ||
            !net::multiplayer(*worlds[static_cast<std::size_t>(i)]).set_peer(client)) {
            return fail("a client didn't start");
        }
        connections.push_back(on_server);
        connections.push_back(on_client);
    }
    if (!net::multiplayer(*worlds[0]).set_peer(server)) {
        return fail("the server didn't start");
    }
    std::vector<std::string> ignored;
    const auto step = [&] {
        for (auto& w : worlds) {
            w->step(1.0 / 60.0);
        }
        for (std::size_t i = 0; i < 4; i += 2) {
            read_mail(*connections[i + 1], mailboxes[i], ignored, "");
            read_mail(*connections[i], mailboxes[i + 1], ignored, "");
        }
    };
    if (!poll_until(step, [&] {
            return net::multiplayer(*worlds[1]).peer_ids().size() == 2 &&
                   net::multiplayer(*worlds[2]).peer_ids().size() == 2;
        })) {
        return fail("the clients didn't hear of each other");
    }
    std::printf("  alice and bob each know 2 peers: the server and the other client\n");
    (void)net::multiplayer(*worlds[1]).rpc("table", "say", "hi, bob");
    poll_until(step, [&] { return heard.size() == 2; });
    std::ranges::sort(heard);
    for (const std::string& line : heard) {
        std::printf("%s\n", line.c_str());
    }
    return 0;
}
