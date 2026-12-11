#include "../engine/net/src/stun.hpp"

#include "slash/net/webrtc.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace net = slash::net;
namespace stun = slash::net::stun;
using Channel = net::WebRtcDataChannel;
using Connection = net::WebRtcPeerConnection;

std::vector<std::uint8_t> bytes(std::string_view text) {
    return {text.begin(), text.end()};
}

std::string text(std::span<const std::uint8_t> data) {
    return {data.begin(), data.end()};
}

// Polls until done says so, for up to ten seconds.
bool pump(const std::function<void()>& poll, const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        poll();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// Passes descriptions and candidates between two connections, as a signaling server would.
void wire(Connection& a, Connection& b) {
    a.set_on_session_description([&a, &b](const std::string& type, const std::string& sdp) {
        REQUIRE(a.set_local_description(type, sdp).ok());
        REQUIRE(b.set_remote_description(type, sdp).ok());
    });
    b.set_on_session_description([&a, &b](const std::string& type, const std::string& sdp) {
        REQUIRE(b.set_local_description(type, sdp).ok());
        REQUIRE(a.set_remote_description(type, sdp).ok());
    });
    a.set_on_ice_candidate([&b](const std::string& media, int index, const std::string& name) {
        CHECK(b.add_ice_candidate(media, index, name).ok());
    });
    b.set_on_ice_candidate([&a](const std::string& media, int index, const std::string& name) {
        CHECK(a.add_ice_candidate(media, index, name).ok());
    });
}

std::string take(Channel& channel) {
    auto packet = channel.get_packet();
    REQUIRE(packet.ok());
    return text(packet.value());
}

} // namespace

TEST_CASE("STUN messages carry ICE's attributes, integrity and fingerprint") {
    // RFC 5769 2.1: a request with a SOFTWARE attribute ICE skips, keyed by its password.
    const std::array<std::uint8_t, 108> sample{
        0x00, 0x01, 0x00, 0x58, 0x21, 0x12, 0xa4, 0x42, 0xb7, 0xe7, 0xa7, 0x01, 0xbc, 0x34,
        0xd6, 0x86, 0xfa, 0x87, 0xdf, 0xae, 0x80, 0x22, 0x00, 0x10, 0x53, 0x54, 0x55, 0x4e,
        0x20, 0x74, 0x65, 0x73, 0x74, 0x20, 0x63, 0x6c, 0x69, 0x65, 0x6e, 0x74, 0x00, 0x24,
        0x00, 0x04, 0x6e, 0x00, 0x01, 0xff, 0x80, 0x29, 0x00, 0x08, 0x93, 0x2f, 0xf9, 0xb1,
        0x51, 0x26, 0x3b, 0x36, 0x00, 0x06, 0x00, 0x09, 0x65, 0x76, 0x74, 0x6a, 0x3a, 0x68,
        0x36, 0x76, 0x59, 0x20, 0x20, 0x20, 0x00, 0x08, 0x00, 0x14, 0x9a, 0xea, 0xa7, 0x0c,
        0xbf, 0xd8, 0xcb, 0x56, 0x78, 0x1e, 0xf2, 0xb5, 0xb2, 0xd3, 0xf2, 0x49, 0xc1, 0xb5,
        0x71, 0xa2, 0x80, 0x28, 0x00, 0x04, 0xe5, 0x7a, 0x3b, 0xcf};
    const auto decoded = stun::decode(sample);
    REQUIRE(decoded.has_value());
    CHECK(decoded->type == stun::kBindingRequest);
    CHECK(decoded->username == "evtj:h6vY");
    CHECK(decoded->priority == 0x6e0001ffU);
    CHECK(decoded->ice_controlled == 0x932ff9b151263b36ULL);
    CHECK(stun::check_integrity(sample, "VOkJxbRl1RmTxUk/WvJxBt"));
    CHECK_FALSE(stun::check_integrity(sample, "wrong"));
    std::array<std::uint8_t, 108> broken = sample;
    broken[30] ^= 1U;
    CHECK_FALSE(stun::decode(broken).has_value());

    stun::Message response;
    response.type = stun::kBindingSuccess;
    response.transaction = decoded->transaction;
    response.mapped = stun::Address{0xC0000201U, 32853};
    response.use_candidate = true;
    response.ice_controlling = 7;
    const auto encoded = stun::encode(response, "secret");
    CHECK(stun::is_stun(encoded));
    CHECK(stun::check_integrity(encoded, "secret"));
    const auto back = stun::decode(encoded);
    REQUIRE(back.has_value());
    CHECK(back->type == stun::kBindingSuccess);
    CHECK(back->transaction == decoded->transaction);
    CHECK(back->mapped == stun::Address{0xC0000201U, 32853});
    CHECK(back->use_candidate);
    CHECK(back->ice_controlling == 7U);
    CHECK(back->has_integrity);
    CHECK(stun::crc32(bytes("123456789")) == 0xCBF43926U);
}

TEST_CASE("two peers connect and talk over data channels") {
    REQUIRE(net::webrtc_supported());
    Connection a;
    Connection b;
    wire(a, b);
    std::shared_ptr<Channel> received;
    b.set_on_data_channel(
        [&received](std::shared_ptr<Channel> channel) { received = std::move(channel); });
    net::DataChannelOptions chat_options;
    chat_options.protocol = "chat";
    auto chat = a.create_data_channel("chat", chat_options).value();
    net::DataChannelOptions unreliable;
    unreliable.negotiated = true;
    unreliable.id = 7;
    unreliable.ordered = false;
    unreliable.max_retransmits = 0;
    auto fast_a = a.create_data_channel("fast", unreliable).value();
    auto fast_b = b.create_data_channel("fast", unreliable).value();
    CHECK(chat->ready_state() == Channel::ReadyState::Connecting);
    CHECK(a.signaling_state() == Connection::SignalingState::Stable);

    REQUIRE(a.create_offer().ok());
    const auto poll = [&] {
        a.poll();
        b.poll();
    };
    REQUIRE(pump(poll, [&] {
        return received && received->ready_state() == Channel::ReadyState::Open &&
               chat->ready_state() == Channel::ReadyState::Open &&
               fast_a->ready_state() == Channel::ReadyState::Open &&
               fast_b->ready_state() == Channel::ReadyState::Open;
    }));
    CHECK(a.connection_state() == Connection::ConnectionState::Connected);
    CHECK(b.connection_state() == Connection::ConnectionState::Connected);
    CHECK(a.signaling_state() == Connection::SignalingState::Stable);
    CHECK(b.signaling_state() == Connection::SignalingState::Stable);
    CHECK(received->label() == "chat");
    CHECK(received->protocol() == "chat");
    CHECK(received->id() == chat->id());
    CHECK(received->is_ordered());
    CHECK_FALSE(received->is_negotiated());
    CHECK(fast_a->id() == 7);
    CHECK(fast_a->max_retransmits() == 0);

    // Text and bytes arrive as what they were sent as, empty ones too, both ways.
    chat->set_write_mode(net::WriteMode::Text);
    REQUIRE(chat->put_packet(bytes("hello")).ok());
    REQUIRE(chat->put_packet({}).ok());
    REQUIRE(received->put_packet(bytes("back")).ok());
    std::vector<std::uint8_t> big(100000);
    for (std::size_t i = 0; i < big.size(); ++i) {
        big[i] = static_cast<std::uint8_t>(i * 7);
    }
    chat->set_write_mode(net::WriteMode::Binary);
    REQUIRE(chat->put_packet(big).ok());
    REQUIRE(fast_b->put_packet(bytes("quick")).ok());
    REQUIRE(pump(poll, [&] {
        return received->available_packet_count() == 3 && chat->available_packet_count() == 1 &&
               fast_a->available_packet_count() == 1;
    }));
    CHECK(take(*received) == "hello");
    CHECK(received->was_string_packet());
    CHECK(take(*received).empty());
    CHECK(received->was_string_packet());
    auto large = received->get_packet();
    REQUIRE(large.ok());
    CHECK(std::vector<std::uint8_t>(large.value().begin(), large.value().end()) == big);
    CHECK_FALSE(received->was_string_packet());
    CHECK(take(*chat) == "back");
    CHECK(take(*fast_a) == "quick");
    CHECK(chat->buffered_amount() == 0);

    // A channel closes on both sides; the connection stays.
    chat->close();
    REQUIRE(pump(poll, [&] {
        return chat->ready_state() == Channel::ReadyState::Closed &&
               received->ready_state() == Channel::ReadyState::Closed;
    }));
    CHECK_FALSE(chat->put_packet(bytes("late")).ok());
    CHECK(fast_a->ready_state() == Channel::ReadyState::Open);

    a.close();
    CHECK(a.connection_state() == Connection::ConnectionState::Closed);
    CHECK(fast_a->ready_state() == Channel::ReadyState::Closed);
    REQUIRE(pump(poll, [&] { return fast_b->ready_state() == Channel::ReadyState::Closed; }));
}

TEST_CASE("data channel options and descriptions are checked") {
    Connection connection;
    net::DataChannelOptions both;
    both.max_packet_life_time = 10;
    both.max_retransmits = 1;
    CHECK_FALSE(connection.create_data_channel("x", both).ok());
    net::DataChannelOptions no_id;
    no_id.negotiated = true;
    CHECK_FALSE(connection.create_data_channel("x", no_id).ok());
    CHECK_FALSE(connection.set_remote_description("offer", "v=0\r\n").ok());
    CHECK_FALSE(connection.set_remote_description("pranswer", "v=0\r\n").ok());
    CHECK_FALSE(connection.set_local_description("answer", "").ok());
    CHECK_FALSE(
        connection.add_ice_candidate("0", 0, "candidate:1 1 udp 1 fe80::1 5000 typ host").ok());
}

TEST_CASE("WebRTC multiplayer peers connect as a server and clients, and as a mesh") {
    const auto link = [](net::WebRtcMultiplayerPeer& left, int left_id,
                         net::WebRtcMultiplayerPeer& right, int right_id,
                         std::vector<std::shared_ptr<Connection>>& keep) {
        auto a = std::make_shared<Connection>();
        auto b = std::make_shared<Connection>();
        wire(*a, *b);
        REQUIRE(left.add_peer(a, right_id).ok());
        REQUIRE(right.add_peer(b, left_id).ok());
        REQUIRE(a->create_offer().ok());
        keep.push_back(a);
        keep.push_back(b);
    };

    SUBCASE("server and clients") {
        net::WebRtcMultiplayerPeer server;
        net::WebRtcMultiplayerPeer alice;
        net::WebRtcMultiplayerPeer bob;
        REQUIRE(server.create_server({net::TransferMode::Unreliable}).ok());
        REQUIRE(alice.create_client(20, {net::TransferMode::Unreliable}).ok());
        REQUIRE(bob.create_client(30, {net::TransferMode::Unreliable}).ok());
        CHECK(server.is_server());
        CHECK(server.is_server_relay_supported());
        CHECK(alice.connection_status() == net::ConnectionStatus::Connecting);
        CHECK_FALSE(alice.add_peer(std::make_shared<Connection>(), 30).ok());
        std::vector<std::shared_ptr<Connection>> keep;
        link(server, 1, alice, 20, keep);
        link(server, 1, bob, 30, keep);
        const auto poll = [&] {
            server.poll();
            alice.poll();
            bob.poll();
        };
        REQUIRE(pump(poll, [&] {
            return alice.connection_status() == net::ConnectionStatus::Connected &&
                   bob.connection_status() == net::ConnectionStatus::Connected &&
                   server.connected_peers().size() == 2;
        }));
        const auto events = server.take_events();
        CHECK(events.size() == 2);
        CHECK(alice.take_events() ==
              std::vector<net::PeerEvent>{{net::PeerEvent::Kind::Connected, 1}});

        // Clients send to the server whatever the target; the server reaches each or all.
        alice.set_target_peer(30);
        alice.set_transfer_mode(net::TransferMode::UnreliableOrdered);
        REQUIRE(alice.put_packet(bytes("from alice")).ok());
        server.set_target_peer(net::kTargetPeerBroadcast);
        server.set_transfer_channel(1);
        REQUIRE(server.put_packet(bytes("to all")).ok());
        server.set_transfer_channel(0);
        server.set_target_peer(-20);
        REQUIRE(server.put_packet(bytes("not alice")).ok());
        server.set_transfer_channel(2);
        CHECK_FALSE(server.put_packet(bytes("no channel")).ok());
        REQUIRE(pump(poll, [&] {
            return server.available_packet_count() == 1 && alice.available_packet_count() == 1 &&
                   bob.available_packet_count() == 2;
        }));
        CHECK(server.packet_peer() == 20);
        CHECK(server.packet_mode() == net::TransferMode::UnreliableOrdered);
        CHECK(text(server.get_packet().value()) == "from alice");
        CHECK(alice.packet_channel() == 1);
        CHECK(alice.packet_mode() == net::TransferMode::Unreliable);
        CHECK(text(alice.get_packet().value()) == "to all");
        std::vector<std::string> got;
        while (bob.available_packet_count() > 0) {
            got.push_back(text(bob.get_packet().value()));
        }
        std::sort(got.begin(), got.end());
        CHECK(got == std::vector<std::string>{"not alice", "to all"});

        // A client that leaves is gone on the server.
        alice.close();
        REQUIRE(pump(poll, [&] { return server.connected_peers().size() == 1; }));
        CHECK(server.take_events() ==
              std::vector<net::PeerEvent>{{net::PeerEvent::Kind::Disconnected, 20}});
    }

    SUBCASE("mesh") {
        std::array<net::WebRtcMultiplayerPeer, 3> peers;
        for (std::size_t i = 0; i < peers.size(); ++i) {
            REQUIRE(peers.at(i).create_mesh(static_cast<int>(i) + 1).ok());
        }
        CHECK_FALSE(peers[0].is_server_relay_supported());
        std::vector<std::shared_ptr<Connection>> keep;
        link(peers[0], 1, peers[1], 2, keep);
        link(peers[0], 1, peers[2], 3, keep);
        link(peers[1], 2, peers[2], 3, keep);
        const auto poll = [&] {
            for (auto& peer : peers) {
                peer.poll();
            }
        };
        REQUIRE(pump(poll, [&] {
            return peers[0].connected_peers().size() == 2 &&
                   peers[1].connected_peers().size() == 2 && peers[2].connected_peers().size() == 2;
        }));
        peers[2].set_target_peer(2);
        REQUIRE(peers[2].put_packet(bytes("direct")).ok());
        REQUIRE(pump(poll, [&] { return peers[1].available_packet_count() == 1; }));
        CHECK(peers[1].packet_peer() == 3);
        CHECK(text(peers[1].get_packet().value()) == "direct");
        CHECK(peers[0].available_packet_count() == 0);
    }
}

TEST_CASE("a WebRTC client that loses its server is disconnected") {
    REQUIRE(net::webrtc_supported());
    net::WebRtcMultiplayerPeer server;
    net::WebRtcMultiplayerPeer bob;
    REQUIRE(server.create_server({}).ok());
    REQUIRE(bob.create_client(30, {}).ok());
    auto a = std::make_shared<Connection>();
    auto b = std::make_shared<Connection>();
    wire(*a, *b);
    REQUIRE(server.add_peer(a, 30).ok());
    REQUIRE(bob.add_peer(b, 1).ok());
    REQUIRE(a->create_offer().ok());
    const auto poll = [&] {
        server.poll();
        bob.poll();
    };
    REQUIRE(
        pump(poll, [&] { return bob.connection_status() == net::ConnectionStatus::Connected; }));
    (void)bob.take_events();

    server.close();
    REQUIRE(
        pump(poll, [&] { return bob.connection_status() != net::ConnectionStatus::Connected; }));
    CHECK(bob.connection_status() == net::ConnectionStatus::Disconnected);
    CHECK(bob.take_events() ==
          std::vector<net::PeerEvent>{{net::PeerEvent::Kind::Disconnected, 1}});
}
