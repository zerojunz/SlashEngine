# Networking

Games talk over the network. A peer is one machine's end of the game's network: a server is peer
1, and each client joins it with an ID of its own. Transports are kinds of peer, so code written
against `net::Peer` runs over any of them.

Status: current · Updated: 2026-11-28

Parts of this area are ported from [Godot Engine](https://godotengine.org) (MIT); see [THIRD_PARTY.md](../../THIRD_PARTY.md).

| Peer | Header | Where |
| --- | --- | --- |
| `net::ENetPeer` | `slash/net/enet.hpp` | Reliable UDP over [ENet](https://github.com/lsalzman/enet): macOS, Windows, Linux, iOS and Android. Not on the web, whose browsers have no UDP sockets. IPv4 only |
| `net::WebSocketMultiplayerPeer` | `slash/net/websocket.hpp` | Messages over WebSocket, reliable and in order: servers and clients on every platform but the web, where games join as clients through the browser's WebSocket |
| `net::WebRtcMultiplayerPeer` | `slash/net/webrtc.hpp` | Peer-to-peer [WebRTC](#webrtc) data channels that the game signals itself: natively (ICE with STUN, DTLS by Mbed TLS, SCTP by [usrsctp](https://github.com/sctplab/usrsctp)) and on the web through the browser's RTCPeerConnection. As a server and clients, or a mesh |
| `net::OfflinePeer` | `slash/net/peer.hpp` | A server with no one else, always connected: a game played alone runs the same code it runs online |
| `net::LocalPeer` | `slash/net/local.hpp` | A [local network](#local-networks) in one program, with emulated lag and loss: tests, examples and sessions in one process |

A world's multiplayer runs on a peer: it admits the peers that join, tells clients about each
other through the server, relays their packets and calls remote procedures on entities, and
replicates entities and their fields. Sessions and exported games give every world one, offline
until it hosts or joins, and agents drive it with the `net.*` commands. Game code also calls web APIs
with [HTTP requests](#http-requests). A game exported as a
[dedicated server](game-projects.md#dedicated-servers) runs headless in real time, and its code
hosts when `world::is_dedicated_server(world)` says so.

## Peers

```cpp
#include "slash/net/enet.hpp"
namespace net = slash::net;

net::ENetPeer server;
(void)server.create_server(7000, /*max_clients=*/8);

net::ENetPeer client;
(void)client.create_client("127.0.0.1", 7000);

// Once a frame or tick, on each machine:
client.poll();
for (const net::PeerEvent& event : client.take_events()) {
    // event.kind is Connected or Disconnected; event.peer is the peer's ID (1 for the server).
}
while (client.available_packet_count() > 0) {
    const int from = client.packet_peer(); // read these before get_packet()
    auto packet = client.get_packet();     // valid until the next get_packet() or poll()
}
```

`poll()` takes in what arrived and sends what waits; nothing happens between calls. Packets wait
in the order they arrived, each with the peer that sent it (`packet_peer`), its transfer channel
(`packet_channel`) and how it travelled (`packet_mode`), which describe the next packet
`get_packet()` returns. Peers joining and leaving wait in `take_events()`.

| Call | Does |
| --- | --- |
| `set_target_peer(id)` | Where later packets go: a peer's ID, `kTargetPeerBroadcast` (0) for everyone, or minus an ID for everyone but that peer. A client's packets always go to the server, which relays |
| `set_transfer_mode(mode)` | `Reliable` (the default: arrives, in order), `UnreliableOrdered` (may be lost; older packets arriving after newer ones are dropped) or `Unreliable` (may be lost or arrive out of order) |
| `set_transfer_channel(n)` | Channel 0 is the default; each other channel keeps its own order, so a stream of positions doesn't wait behind chat messages |
| `put_packet(bytes)` | Sends to the target with the mode and channel set; fails while connecting, for a target that isn't connected, or for a channel past what the server allows |
| `disconnect_peer(id, force)` | Disconnects a peer (a client passes 1 to leave); with `force`, at once and without telling it |
| `set_refuse_new_connections(true)` | Turns away peers that try to join from now on. Over ENet the client hears the server connect, then disconnect, since ENet completes its handshake first; the server reports neither |
| `close()` | Disconnects everyone and stops; `unique_id()` is 0 again |
| `unique_id()` | 1 on a server, the client's ID on a client, 0 when inactive |
| `connection_status()` | `Disconnected`, `Connecting` (a client until the server answers) or `Connected` |

## ENet

`create_server(port, max_clients = 32, max_channels = 0, in_bandwidth = 0, out_bandwidth = 0)`
listens on a port for up to `max_clients` (1 to 4095), with `max_channels` transfer channels
besides channel 0 (0: as many as ENet allows, 254) and bandwidth limits in bytes a second (0:
none). Port 0 picks a free port, which `local_port()` reports. A full server leaves new clients
unanswered until ENet's timeout ends their attempt.

`create_client(address, port, channel_count = 0, in_bandwidth = 0, out_bandwidth = 0, local_port
= 0)` connects to a server by IPv4 address or host name. The client picks its ID at random
(`net::generate_unique_id()`: above 1, below 2^31) and sends it with the connection; the server
turns away an ID below 2 or one already taken. The client is connected, and hears peer 1 connect,
once the server answers.

`set_bind_ip(ip)` picks the address servers and clients bind to: `"*"` (any, the default) or an
IPv4 address such as `"127.0.0.1"` to listen on this machine only. `round_trip_time(id)` gives a
connected peer's mean round trip in milliseconds.

ENet's channels 0 and 1 carry transfer channel 0's reliable and unreliable packets, and transfer
channel n is ENet channel n + 1. Unreliable packets above ENet's MTU
(1,392 bytes) are split and lost whole if a piece is lost. `net::enet_supported()` is false on
the web.

[`examples/enet-peers`](../../examples/enet-peers/) runs a server and three clients on one
machine.

## WebSocket

```cpp
#include "slash/net/websocket.hpp"

auto server = std::make_shared<net::WebSocketMultiplayerPeer>();
(void)server->create_server(9080);                         // every platform but the web

auto client = std::make_shared<net::WebSocketMultiplayerPeer>();
(void)client->create_client("ws://game.example.com:9080/play"); // the web too
```

`WebSocketMultiplayerPeer`: a server listens on a TCP port (`create_server(port,
bind_address = "*")`; port 0 picks a free one, which `local_port()` reports) and gives each
client that finishes its handshake an ID in a first binary message of four bytes; a client
counts as connected, and hears peer 1 connect, once that arrives. Every packet travels
reliably and in order on channel 0, whatever transfer mode it asks for, and clients reach each
other through the server's relay. A client that doesn't finish its handshake within
`set_handshake_timeout` seconds (3) is dropped. `peer(id)` gives a connected peer's
`WebSocketPeer`.

`net::WebSocketPeer` is one connection, for games that talk to a WebSocket service of their own:
`connect_to_url(url)`, then `poll()` once a tick, `ready_state()` (`Connecting`, `Open`,
`Closing`, `Closed`), `send_text` and `put_packet` (binary), and `get_packet` with
`was_string_packet()` to tell text from bytes. `close(code, reason)` starts a clean close, which
`close_code()` and `close_reason()` report once the other side answers (-1 and `""` after one
that wasn't clean). Settings are taken when a connection starts, on a peer or on a multiplayer
peer for each of its connections:

| Setting | Default | Means |
| --- | --- | --- |
| `set_supported_protocols` | none | Subprotocols this side speaks. A server that lists some refuses a client that shares none of them; a client gets the one the server picked in `selected_protocol()` |
| `set_handshake_headers` | none | Extra `Name: value` lines in a client's handshake (not on the web, whose browsers send their own) |
| `set_inbound_buffer_size` | 65535 | The largest message taken in, in bytes; a bigger one closes the connection with code 1009 |
| `set_outbound_buffer_size` | 65535 | Bytes that may wait to be sent; a send past them fails |
| `set_max_queued_packets` | 4096 | Messages that may wait in either direction |
| `set_heartbeat_interval` | 0 | Seconds between pings; a ping unanswered by the next closes the connection (not on the web) |

Natively, connections are `ws://` over TCP with [wslay](https://github.com/tatsuhiro-t/wslay)'s
framing, on the sockets ENet brings, and IPv4 only. On the web, the browser's WebSocket connects
to `ws://` and `wss://` URLs alike, and `net::websocket_server_supported()` is false.

### wss://

`wss://` is WebSocket over TLS, by Mbed TLS. What a connection trusts and shows is a
`net::TlsOptions` (`slash/net/tls.hpp`):

```cpp
// A server shows its certificate chain and private key (PEM).
(void)server->create_server(9443, "*", net::TlsOptions::server(key_pem, certificate_pem));
// A client checks the server's certificate against the system's certificates by default,
(void)client->create_client("wss://game.example.com:9443/play");
// against certificates it is given (and, optionally, another name than the URL's host),
(void)client->create_client(url, net::TlsOptions::client(ca_pem, "game.example.com"));
// or takes any, for tests only.
(void)client->create_client(url, net::TlsOptions::client_unsafe());
```

`WebSocketPeer::connect_to_url(url, tls)` takes the same options. The system's certificates
are `SSL_CERT_FILE`'s, the Windows root store, the usual bundle files on Linux and Android's
folder; on macOS and iOS the platform's own trust (`SecTrust`) decides, as for `https://`. A
client refuses a certificate that isn't trusted or doesn't name the host it asked for, and
closes. On the web the browser checks certificates itself, so only a server's options are
refused there.

`net::generate_self_signed_certificate(issuer_name, not_before, not_after)` makes a certificate
that is its own issuer and its key, with an elliptic curve key (P-256): for
tests and servers on a local network, whose clients pass the certificate as their trusted chain.
A client checks its `CN` against the host it connects to.

[`examples/websocket-peers`](../../examples/websocket-peers/) runs a server and two clients over
WebSocket, and a world's remote calls through them over `wss://`.

## WebRTC

WebRTC connects two games directly, through NATs, with data channels between them. A
`net::WebRtcPeerConnection` is one connection; games pass its offer, answer and ICE candidates
to the other side over a signaling channel of their own (a WebSocket server, a lobby service),
which the engine leaves to them:

```cpp
#include "slash/net/webrtc.hpp"

net::WebRtcConfiguration config;
config.ice_servers.push_back({.urls = {"stun:stun.example.com:3478"}});
auto connection = std::make_shared<net::WebRtcPeerConnection>();
(void)connection->initialize(config);
connection->set_on_session_description([&](const std::string& type, const std::string& sdp) {
    (void)connection->set_local_description(type, sdp);
    signaling.send(type, sdp); // the game's own
});
connection->set_on_ice_candidate([&](const std::string& media, int index, const std::string& name) {
    signaling.send_candidate(media, index, name);
});
auto chat = connection->create_data_channel("chat").value();
(void)connection->create_offer();
// The other side: set_remote_description("offer", sdp) answers by itself, through its own
// session description callback; each side passes what it hears to add_ice_candidate.
// Once a frame: connection->poll();
```

| Call | Does |
| --- | --- |
| `initialize(config)` | Starts with STUN and TURN servers (`IceServer`: URLs, user name, credential); a connection starts with none when first used. Native connections use STUN servers and skip TURN ones |
| `create_data_channel(label, options)` | A channel, made before the offer (or, negotiated, on both sides before answering). `DataChannelOptions`: `ordered` (true), `max_packet_life_time` in milliseconds or `max_retransmits` (not both; -1: resend until it arrives), `protocol`, and `negotiated` with an `id` from 0 to 65534 for a channel both sides make themselves instead of announcing it |
| `create_offer()` | Makes an offer, which the next `poll()` hands to the session description callback |
| `set_local_description(type, sdp)` | Takes what this side made (`"offer"` or `"answer"`) and starts gathering candidates |
| `set_remote_description(type, sdp)` | Takes the other side's offer, and answers it through the callback, or its answer |
| `add_ice_candidate(media, index, name)` | Takes one of the other side's candidates (`"candidate:..."`; `""` ends them) |
| `poll()` | Sends, receives and calls the callbacks: session descriptions, ICE candidates and data channels the other side announced |
| `connection_state()` | `New`, `Connecting`, `Connected`, `Disconnected` (nothing heard for 10 seconds), `Failed` (30) or `Closed` |
| `gathering_state()`, `signaling_state()` | As RTCPeerConnection's `iceGatheringState` and `signalingState` |

A `net::WebRtcDataChannel` is open once `ready_state()` says so. `put_packet` sends text or
bytes as `set_write_mode` says (bytes by default), messages up to 262,144 bytes wait in
`get_packet()` with `was_string_packet()` telling them apart, `buffered_amount()` counts what
waits to be sent, and `close()` closes the channel on both sides.

`net::WebRtcMultiplayerPeer` is a [peer](#peers) over WebRTC connections that the game signals:
`create_server()`, `create_client(id)` (an ID above 1) or `create_mesh(id)`, then
`add_peer(connection, id)` for each other peer before its connection offers or answers. Each
peer gets three negotiated channels (reliable, unreliable in order, unreliable, giving up on a
message after `unreliable_lifetime` milliseconds, 1 by default) and one more for each transfer
mode in the list given at creation, which carry transfer channels 1 and up; a peer counts as
connected once they open. As a server and clients, clients add only the server and reach each
other through its relay; in a mesh every peer connects to every other. `remove_peer(id)`,
`has_peer(id)`, `peer_connection(id)` and `connected_peers()` manage them.

Natively, a connection uses one UDP socket (IPv4) with host candidates (the machine's address on
its default route and loopback) and server-reflexive ones from STUN servers, learns peer-reflexive
ones from the other side's checks, and nominates as RFC 8445 does; browsers that hide their
addresses behind `.local` names are reached that way too. DTLS 1.2 keys each side to the
certificate its description's fingerprint names, and SCTP carries the channels with the data
channel establishment protocol (RFC 8832). On the web the browser does all of it, and the calls
are the same. `net::webrtc_supported()` is true on every platform.

[`examples/webrtc-peers`](../../examples/webrtc-peers/) signals two connections through a
mailbox and plays three worlds over `WebRtcMultiplayerPeer`.

## A world's multiplayer

```cpp
#include "slash/net/multiplayer.hpp"

net::install(world); // the world's multiplayer, offline, and the system that polls it
auto peer = std::make_shared<net::ENetPeer>();
(void)peer->create_client("game.example.com", 7000);
(void)net::multiplayer(world).set_peer(peer);
```

`net::install` gives a world its `net::Multiplayer` and the `multiplayer` system (priority -950,
right after `input`), which polls it at the start of each tick, before any system
runs. It starts on an `OfflinePeer`; `set_peer` takes a peer that
is connecting or connected (null goes back offline) and forgets the peers and caches of the one
before.

Its events are world events (`World::events()`, `events.read`), each with data `{"peer": id}`:

| Event | When |
| --- | --- |
| `peer_connected`, `peer_disconnected` | A peer joined or left. A client hears the server (peer 1) and, through it, every other client |
| `connected_to_server` | A client joined its server |
| `connection_failed` | A client's connection failed before it joined |
| `server_disconnected` | The connection ended, by either side |
| `peer_authenticating`, `peer_authentication_failed` | A joining peer waits for authentication, or left or timed out during it |
| `peer_packet` | Raw bytes arrived (`{"peer", "size"}`); `take_packets()` returns them |

`peer_ids()` lists the connected peers, `unique_id()` and `is_server()` describe this one, and
`disconnect_peer(id)` drops a peer without reporting it. With `set_server_relay(false)` the
server neither tells clients about each other nor relays their packets.

**Authentication.** With `set_auth_callback(fn)`, a joining peer waits in
`authenticating_peer_ids()` while the two sides exchange `send_auth(id, bytes)`, which reach the
other side's callback, until each calls `complete_auth(id)`; one that doesn't finish within
`set_auth_timeout(seconds)` (3 by default, 0 for none) is dropped. Both sides need a callback.

**Raw packets.** `send_bytes(bytes, id = 0, mode = Reliable, channel = 0)` sends bytes to a peer,
everyone (0) or all but one (minus an ID), relayed by the server between clients.

## Remote procedure calls

Every peer registers the same procedures, by name, with their RPC settings, and calls them
on an entity by its ID:

```cpp
net::Multiplayer& mp = net::multiplayer(world);
mp.add_rpc("move",
           {.mode = net::RpcMode::Authority, // only the entity's authority may call it
            .transfer_mode = net::TransferMode::UnreliableOrdered,
            .channel = 1,
            .component = "Transform2D"}, // a procedure of entities with a Transform2D
           [](world::World& world, entt::entity entity, const json::Value& args) {
               // net::multiplayer(world).remote_sender_id() is the caller.
           });
(void)mp.rpc("player", "move", json::Array{120, 64});         // every peer
(void)mp.rpc("player", "move", json::Array{120, 64}, 1);      // the server alone
```

| Setting | Means |
| --- | --- |
| `mode` | `Authority` (the default): only the peer the entity answers to may call it. `AnyPeer`: every peer. `Disabled`: no one. A call that isn't allowed is refused where it arrives, with an error logged |
| `call_local` | The call also runs on the peer that makes it (`remote_sender_id()` is then its own ID). Without it, calling yourself is refused |
| `transfer_mode`, `channel` | How the call travels |
| `component` | The component an entity needs for the procedure to be its own; `""` for every entity |

The arguments are one JSON value (`null` for none), sent as compact JSON text. An entity answers
to peer 1 unless `set_authority(id, peer)` says otherwise; by default that also sets the entities
placed under it (`Transform2D` and `Transform3D` children) and those its instanced scene brought.
Every peer sets the same authorities.

The first call on an entity to a peer carries the entity's ID, and the peer answers with a short
number used from then on, after checking that both sides have the same procedures for it (an
error is logged if not).

[`examples/multiplayer-rpc`](../../examples/multiplayer-rpc/) plays a game on three worlds in one
program.

## Replication

Two components replicate a world, `NetSpawner` and `NetSync`.
Every peer loads the same scene with them; only entities with IDs take part.

```json
"spawner": {"components": {"NetSpawner": {
  "spawnable_scenes": ["prefabs/bullet.prefab.json"], "spawn_path": "level"}}},
```

```json
{
  "components": {
    "Transform2D": {},
    "NetSync": {"properties": [
      {"path": "Transform2D/position"},
      {"path": "Sprite2D/modulate/a", "spawn": false, "replication_mode": "on_change"}
    ]}
  },
  "format": 1
}
```

**Spawning.** When the spawner's authority places an entity that extends one of
`spawnable_scenes` among `spawn_path`'s `Transform2D` or `Transform3D` children, the entity is
spawned on every peer that can see it, with the same ID and under the same parent, and
despawned there when it is destroyed. Peers that join later are sent what was spawned before,
and a peer that leaves (or a server that goes) takes what it spawned with it. Each peer hears a
`spawned` or `despawned` world event, with the entity's ID and data `{"spawner": id}`.
`spawn_limit` caps how many a spawner has out at once.

A custom spawn is made by code on every peer:

```cpp
net::Multiplayer& mp = net::multiplayer(world);
mp.set_spawn_function("spawner", [](world::World& w, std::string_view id, const json::Value& data)
                                     -> Result<entt::entity> { /* make the entity with this ID */ });
mp.set_enter_function("spawner", [&](world::World& w, entt::entity entity) {
    mp.set_authority(w.id_of(entity), /* the peer it answers to */ 2);
});
(void)mp.spawn("spawner", "p2", json::Array{100, 40}); // on the spawner's authority only
```

The enter function runs on a peer that receives a spawn, once the entity is placed and before
its synchronizers start, as a spawned scene's `_enter_tree`: the place to give it to the peer
that controls it.

**Synchronizing.** A `NetSync` sends the properties of its root (its own entity,
or `root_path`) from its authority to the peers that can see it. A property's `path` is
`"Component/field"`, or part of one (`"Transform2D/position/x"`, `"Sprite2D/modulate/a"`):

| Field | Means |
| --- | --- |
| `spawn` | Sent with the entity when a spawner spawns it, set before anything sees it (`true`) |
| `replication_mode` | `"always"`: in every sync, unreliably, the newest kept. `"on_change"`: reliably, when it changes. `"never"`: only at spawn |
| `replication_interval`, `delta_interval` | Seconds of world time between syncs and between looks for changes; 0 for every tick |

Each sync and change that arrives is a `synchronized` or `delta_synchronized` world event with
the synchronizer's ID. Data from a peer that isn't the synchronizer's authority is refused. The
intervals count world time (the ticks the multiplayer system polls in), so runs repeat.
`set_max_sync_packet_size` and `set_max_delta_packet_size` set the largest packets (1350 and
65535 bytes).

**Visibility.** A synchronizer with `public_visibility` is seen by every peer; without it, only
by those `set_visibility_for(id, peer, true)` names. `add_visibility_filter(id, fn)` adds a test
every peer must pass, checked again each tick before the game's systems (`visibility_update_mode`
`"idle"`), after physics (`"physics"`, by the `multiplayer_visibility` system) or when
`update_visibility(id)` is called (`"none"`). A spawned entity is spawned only on the peers one
of its synchronizers is visible to, and despawned from those that stop seeing it, and remote
calls on an entity with synchronizers go only to the peers that can see it.

Spawns and their synchronizers carry network IDs, and a synchronizer on an entity nothing
spawned is named by the same short number remote calls use.

## Prediction and lag compensation

A game whose players move their own characters predicts them, as Unreal's predicted character
movement does: the server owns the character and has the last word, but the player who drives it
doesn't wait a round trip to see it move. An entity with a `NetPredict` names a prediction
function, the `controller` peer whose inputs drive it, and its `state`, the fields the server
sends back:

```json
"player": {"components": {"Transform2D": {}, "NetPredict": {
  "function": "walk", "controller": 2, "state": ["Transform2D/position"]}}}
```

```cpp
net::Multiplayer& mp = net::multiplayer(world);
// Every peer registers the same functions. One input, one tick: it must move the entity from
// the input and the entity's own state alone, the same way each time.
mp.add_prediction("walk", [](world::World& w, entt::entity e, const json::Value& input,
                             double seconds) {
    w.ecs().get<world::Transform2D>(e).position.x +=
        static_cast<real_t>(input.find("x")->as_double() * 60.0 * seconds);
});
// Each tick, on the controller (or the server, for its own):
(void)mp.input("player", json::Object{{"x", 1}});
```

`input` on the controller runs the function at once and sends the input to the server, with the
last few it hasn't heard back about, so a lost packet loses none. The server runs inputs as they
arrive and, at the end of each tick, the `prediction` system (priority 1220, after every other)
sends each enabled `NetPredict`'s state with the last input it ran. The controller compares that
with what it had after that input; when they differ by more than `tolerance`, it takes the
server's state, runs the inputs since again and emits `prediction_corrected` about the entity
(`error`, `replayed`, `ack`). Other clients keep the server's states and show the entity
`interpolation` seconds behind the newest, blending numbers between two states, so it moves
smoothly though states arrive unevenly. Only the controller and the server may give an entity
inputs; the server takes them only from its controller. Predicted state travels unreliably on
channel 0, as compact JSON, to every peer: a `NetPredict` takes the place of a `NetSync` for its
`state`.

**Lag compensation.** A client shows the others' entities a little in the past, so its shot at
one must be checked against where it saw it, not where the server has it now. The server keeps
where each `NetRewind` was for its `seconds`, and each client tells it which server tick it shows
(with its inputs, or on its own once a tick). On the server, `view_tick(peer)` is that tick and
`rewind(tick, check)` puts every `NetRewind` back where it was then (blending between the two
ticks kept around it), runs `check`, such as a raycast, then puts them back:

```cpp
mp.add_rpc("shoot", {.mode = net::RpcMode::AnyPeer},
           [](world::World& w, entt::entity, const json::Value& aim) {
               net::Multiplayer& mp = net::multiplayer(w);
               mp.rewind(mp.view_tick(mp.remote_sender_id()), [&] {
                   // physics2d::raycast(w, ...) sees the targets where the shooter saw them.
               });
           });
```

`predictions()` and [`net.state`](commands.md#netstate) say what each peer predicts or shows:
inputs pending, the last acked, corrections and the last error. Agents give inputs with
[`net.input`](commands.md#netinput) and check shots with [`net.rewind`](commands.md#netrewind).
[`examples/net-prediction`](../../examples/net-prediction/) plays a game over a slow link.

## Local networks

`net::LocalNetwork` (`slash/net/local.hpp`) links a server and its clients inside one program,
with the lag and loss of a slow link on demand, as Unreal's network emulation: tests, examples
and agents play a multiplayer game in one process, and the same run gives the same result every
time.

```cpp
#include "slash/net/local.hpp"

net::LocalNetwork network({.latency = 6, .loss = 0.05F}); // 6 ticks each way, 5% lost
(void)net::multiplayer(server_world).set_peer(network.host().value());
(void)net::multiplayer(client_world).set_peer(network.join().value()); // ID 2, then 3...
```

`latency` counts the receiver's polls (its world's ticks) a packet waits, and `loss` drops that
share of unreliable packets, drawn from `seed`; reliable ones always arrive. `set_link` changes
them mid-game. A client is connected once its hello and the server's welcome have crossed the
link. The server relays between clients. Sessions in one program link by port with
[`net.host`](commands.md#nethost) and [`net.join`](commands.md#netjoin) and transport `"local"`.

## Commands

Sessions (`slash-cli`, `slash-mcp`, `test.run`) and exported games install a multiplayer in their
world, offline. Game code reaches it with `net::multiplayer(world)`, and agents with
[`net.host`](commands.md#nethost), [`net.join`](commands.md#netjoin),
[`net.state`](commands.md#netstate), [`net.rpc`](commands.md#netrpc) and
[`net.close`](commands.md#netclose). Each `step` polls it, so several sessions, in one program or
several, play one game as their agents step them:

```bash
cli=./build/dev/tools/slash-cli/slash-cli
$cli serve --scene arena.scene.json        # the server's session; prints its URL and token
# then, through that session: net.host {"port": 7000}, and step as the game goes
$cli rpc --project .                       # a player's session, one JSON-RPC message per line
# scene.open {"path": "arena.scene.json"}, net.join {"port": 7000}, step
```

Network traffic is outside undo: undo, a failed command or a dry run puts the session's entities
back, and the other peers keep what they were sent. `Multiplayer::rebind` points what the
multiplayer tracks at the entities put back, which sessions call after each, so they aren't
despawned and spawned again on the other peers. `perf.stats` with `memory` counts its caches and
tracking as the `multiplayer` part.

[`examples/network-sessions`](../../examples/network-sessions/) plays a game on three sessions
with these commands.

## HTTP requests

Game code reaches web APIs (leaderboards, news, downloads) through `slash/net/http.hpp`:
`net::http_get(world, url, done)`, `http_post_json(world, url, json, done)`, or
`http_request(world, {url, method, headers, body, content_type, timeout_seconds}, done)` for
GET, POST, PUT, PATCH, DELETE and HEAD. A request returns its ID at once and never blocks the
tick; `done(world, reply)` runs at the start of a later tick, from the `http` system (priority
-940, after input and multiplayer), on the world's thread, so it may touch the world without locks. Replies that
arrived together run in the order the requests were made. `reply.status` is 0 with `error` when
the server couldn't be reached, the URL isn't http:// or https://, or nothing sends requests;
`reply.header(name)` reads a header, ignoring case (headers aren't read on the web, where
`fetch()` keeps them). `http_cancel(world, id)` forgets a request, and `http_requests(world)`
lists those in flight and the last 32 finished.

`net::install_http(world, sender)` sets how requests go. `runtime::Game` installs it with
`GameOptions::http_sender`, which the game's `main()` (`engine/runtime/src/main.cpp`) gives
engine/ai's HTTP client: natively on a background thread, one request after another, checking
servers' certificates as [AI providers](providers.md) do, and through the browser's `fetch()`
on the web, where CORS applies. Sessions install `net::HttpFakes`, canned replies by URL prefix
and method that agents add with [`net.http_fake`](commands.md#nethttp_fake), and send what no
fake answers over the network only with the `network` capability; [`net.http`](commands.md#nethttp)
lists requests and fakes. [`examples/http-requests`](../../examples/http-requests/) reads and
posts to a leaderboard with fakes standing in for the server; `tests/test_http.cpp` also talks
to a local server.

## Engine notes: Networking

`engine/net` is networking ([docs/reference/networking.md](networking.md)). `net::Peer` is the
transport interface: `poll` takes in what arrived, packets wait with their sender, channel and
transfer mode, and peers joining and leaving wait in `take_events`. Server is peer 1; clients pick
their IDs (`generate_unique_id`). `src/enet.cpp` is the ENet peer, on upstream ENet (IPv4 only),
built from its C files in `cmake/Dependencies.cmake` everywhere but the web (`enet_supported`);
`OfflinePeer` is the peer that is always connected. `src/multiplayer.cpp` is the multiplayer, with
entities addressed by their IDs: `net::install` gives a world its `Multiplayer` (in the world's
context) and the `multiplayer` system (priority -950) that polls it; peers join (through
authentication when there is a callback), the server announces and relays, its signals are world
events, and `add_rpc` and `rpc` call procedures on entities by name with their modes, an RPC's ID
being its index among the entity's procedures (those whose `component` it has) by name. It
replicates by comparing the world with what it tracked at each poll: a `NetSpawner`'s authority
spawns the entities extending its `spawnable_scenes` placed under its `spawn_path` on each peer that
can see them (`spawned` and `despawned` events; custom spawns through `set_spawn_function`), and a
`NetSync` sends its root's properties, `"Component/field[/part]"` read and written through
reflection, as syncs and reliable deltas whose intervals count world time. `src/websocket.cpp` holds
the WebSocket peer: natively `WSLPeer` (the handshake, with Mbed TLS's SHA-1, and wslay's framing
over TCP through ENet's socket calls, `TcpStream` and `TcpServer`; `wss://` through `TlsStream` (on
Mbed TLS), with `net::TlsOptions` as its options and the system's certificates from
`platform::system_ca_certificates`, or `platform::system_trusts` on Apple platforms, as
`engine/ai`'s transport; `generate_self_signed_certificate` makes test certificates in code), on the
web `EMWSPeer` (the browser's WebSocket through `EM_JS`, its events queued for `poll`).
`tests/web/run.mjs` starts an echo server for the web build's test, `test_websocket_web.cpp`.
Sessions and `runtime::Game` install a multiplayer in every world, offline;
`engine/command/src/net.cpp` is `net.host`, `net.join`, `net.state`, `net.rpc` and `net.close`,
which keep the transport beside it in the world's context, and `Session::restore` calls
`Multiplayer::rebind` so entities put back by undo or a failed command stay spawned on the other
peers. Tests talk over 127.0.0.1 on ports the OS picks (`create_server(0)`, `local_port`).
`examples/enet-peers` runs a server and three clients, `examples/multiplayer-rpc` three worlds'
game, `examples/multiplayer-replication` bullets and players replicated between them and
`examples/websocket-peers` the same game's calls over WebSocket, and `examples/network-sessions`
plays a game on three sessions through the commands.
