#include "slash/command/net.hpp"

#include "slash/command/session.hpp"
#include "slash/core/text.hpp"
#include "slash/net/enet.hpp"
#include "slash/net/http.hpp"
#include "slash/net/local.hpp"
#include "slash/net/multiplayer.hpp"
#include "slash/net/websocket.hpp"
#include "slash/platform/file.hpp"
#include "slash/world/components.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace slash::command {
namespace {

constexpr std::int64_t kMaxPort = 65535;
constexpr std::int64_t kMaxClients = 4095;
constexpr std::int64_t kMaxLatency = 600;

// The transport the world's multiplayer runs on, kept beside it for net.state.
struct Network {
    std::string transport = "offline";
    int port = 0; // a server's
    std::weak_ptr<net::ENetPeer> enet;
};

Network& network(world::World& world) {
    auto& ctx = world.ecs().ctx();
    if (!ctx.contains<Network>()) {
        ctx.emplace<Network>();
    }
    return ctx.get<Network>();
}

json::Value property(std::string_view type, std::string_view description) {
    json::Value schema;
    schema["type"] = type;
    schema["description"] = description;
    return schema;
}

json::Value integer_property(std::string_view description, std::int64_t minimum,
                             std::int64_t maximum) {
    json::Value schema = property("integer", description);
    schema["minimum"] = minimum;
    schema["maximum"] = maximum;
    return schema;
}

json::Value transport_property() {
    json::Value schema;
    schema["enum"] = json::Array{"enet", "websocket", "local"};
    schema["description"] = "Default: enet. local links sessions in this program, by port, with "
                            "the lag and loss net.host sets.";
    return schema;
}

json::Value loss_property() {
    json::Value schema = property("number", "local only: the share of unreliable packets lost, "
                                            "0 to 1. Default: 0.");
    schema["minimum"] = 0;
    schema["maximum"] = 1;
    return schema;
}

json::Value params_schema(json::Object properties, json::Array required = {}) {
    json::Value schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    schema["properties"] = std::move(properties);
    if (!required.empty()) {
        schema["required"] = std::move(required);
    }
    return schema;
}

Reply param_error(int error_code, std::string_view path, const std::string& message) {
    json::Value data;
    data["path"] = path;
    return Reply::failure(error_code, std::string(path) + ": " + message, std::move(data));
}

std::string quoted(std::string_view name) {
    return "\"" + std::string(name) + "\"";
}

Reply unknown_entity(const world::World& world, std::string_view id, std::string_view path) {
    std::string message = "no entity has the id " + quoted(id);
    if (const std::string_view hint = closest_match(id, world.ids()); !hint.empty()) {
        message += "; did you mean " + quoted(hint) + "?";
    }
    return param_error(code::kNotFound, path, message);
}

std::string string_param(const json::Value& params, std::string_view name,
                         std::string_view fallback) {
    const json::Value* value = params.find(name);
    return value != nullptr ? value->as_string() : std::string(fallback);
}

int int_param(const json::Value& params, std::string_view name, int fallback) {
    const json::Value* value = params.find(name);
    return value != nullptr ? static_cast<int>(value->as_int()) : fallback;
}

const char* status_name(net::ConnectionStatus status) {
    switch (status) {
    case net::ConnectionStatus::Connecting:
        return "connecting";
    case net::ConnectionStatus::Connected:
        return "connected";
    case net::ConnectionStatus::Disconnected:
        break;
    }
    return "disconnected";
}

// Puts the world's multiplayer on a peer, closing the one before.
Reply use_peer(world::World& world, std::shared_ptr<net::Peer> peer, Network info) {
    net::Multiplayer& multiplayer = net::multiplayer(world);
    multiplayer.peer().close();
    if (auto set = multiplayer.set_peer(std::move(peer)); !set) {
        return Reply::failure(set.error());
    }
    network(world) = std::move(info);
    json::Value out;
    out["transport"] = network(world).transport;
    out["id"] = multiplayer.unique_id();
    out["status"] = status_name(multiplayer.peer().connection_status());
    if (network(world).port != 0) {
        out["port"] = network(world).port;
    }
    return Reply::success(std::move(out));
}

// A PEM file in the project, for TLS.
Result<std::string> read_pem(const Session& session, std::string_view path) {
    auto file = session.resolve_path(path);
    if (!file) {
        return file.error();
    }
    return platform::read_file(file.value());
}

Reply net_host(Session& session, const json::Value& params) {
    const std::string transport = string_param(params, "transport", "enet");
    const int port = int_param(params, "port", 0);
    const std::string bind = string_param(params, "bind_address", "*");
    world::World& world = session.world();
    if (transport == "local") {
        net::LocalLink link{.latency = int_param(params, "latency", 0)};
        if (const json::Value* loss = params.find("loss"); loss != nullptr) {
            link.loss = static_cast<float>(loss->as_double());
        }
        auto opened = net::LocalNetwork::open(port, link);
        if (!opened) {
            return param_error(code::kInvalidArgument, "/port", opened.error().message);
        }
        auto server = opened.value().second->host();
        if (!server) {
            return param_error(code::kInvalidArgument, "/port", server.error().message);
        }
        return use_peer(world, std::move(server).value(),
                        {.transport = transport, .port = opened.value().first, .enet = {}});
    }
    if (params.find("latency") != nullptr || params.find("loss") != nullptr) {
        return param_error(code::kInvalidArgument,
                           params.find("latency") != nullptr ? "/latency" : "/loss",
                           "only the local transport has emulated lag and loss");
    }
    if (transport == "websocket") {
        if (!net::websocket_server_supported()) {
            return param_error(code::kInvalidArgument, "/transport",
                               "this build can't host WebSocket servers");
        }
        std::optional<net::TlsOptions> tls;
        const json::Value* certificate_path = params.find("certificate");
        const json::Value* key_path = params.find("key");
        if (certificate_path != nullptr || key_path != nullptr) {
            if (certificate_path == nullptr || key_path == nullptr) {
                return param_error(code::kInvalidArgument,
                                   certificate_path == nullptr ? "/certificate" : "/key",
                                   "a wss:// server needs both a certificate and a key");
            }
            auto certificate = read_pem(session, certificate_path->as_string());
            if (!certificate) {
                return param_error(code::kNotFound, "/certificate", certificate.error().message);
            }
            auto key = read_pem(session, key_path->as_string());
            if (!key) {
                return param_error(code::kNotFound, "/key", key.error().message);
            }
            tls = net::TlsOptions::server(std::move(key.value()), std::move(certificate.value()));
        }
        auto server = std::make_shared<net::WebSocketMultiplayerPeer>();
        if (auto made = server->create_server(port, bind, std::move(tls)); !made) {
            return param_error(Reply::failure(made.error()).code, "/port", made.error().message);
        }
        const int local = server->local_port();
        return use_peer(world, std::move(server),
                        {.transport = transport, .port = local, .enet = {}});
    }
    if (!net::enet_supported()) {
        return param_error(code::kInvalidArgument, "/transport", "this build has no ENet");
    }
    auto server = std::make_shared<net::ENetPeer>();
    if (auto bound = server->set_bind_ip(bind); !bound) {
        return param_error(code::kInvalidArgument, "/bind_address", bound.error().message);
    }
    if (auto made = server->create_server(port, int_param(params, "max_clients", 32)); !made) {
        return param_error(Reply::failure(made.error()).code, "/port", made.error().message);
    }
    const int local = server->local_port();
    std::weak_ptr<net::ENetPeer> enet = server;
    return use_peer(world, std::move(server),
                    {.transport = transport, .port = local, .enet = std::move(enet)});
}

Reply net_join(Session& session, const json::Value& params) {
    const std::string transport = string_param(params, "transport", "enet");
    const std::string address = string_param(params, "address", "127.0.0.1");
    const int port = int_param(params, "port", 0);
    world::World& world = session.world();
    if (transport == "local") {
        const auto network = net::LocalNetwork::find(port);
        if (network == nullptr || !network->has_server()) {
            return param_error(code::kNotFound, "/port",
                               "no local server on port " + std::to_string(port) +
                                   " in this program; net.host it with transport \"local\"");
        }
        auto client = network->join(int_param(params, "id", 0));
        if (!client) {
            return param_error(code::kInvalidArgument, "/id", client.error().message);
        }
        return use_peer(world, std::move(client).value(),
                        {.transport = transport, .port = 0, .enet = {}});
    }
    if (transport == "websocket") {
        const std::string trust = string_param(params, "tls", "");
        net::TlsOptions tls;
        if (trust == "any") {
            tls = net::TlsOptions::client_unsafe();
        } else if (!trust.empty() && trust != "system") {
            auto trusted = read_pem(session, trust);
            if (!trusted) {
                return param_error(code::kNotFound, "/tls", trusted.error().message);
            }
            tls = net::TlsOptions::client(std::move(trusted.value()));
        }
        auto client = std::make_shared<net::WebSocketMultiplayerPeer>();
        const std::string url = (trust.empty() ? "ws://" : "wss://") + address + ":" +
                                std::to_string(port) + string_param(params, "path", "/");
        if (auto made = client->create_client(url, tls); !made) {
            return param_error(Reply::failure(made.error()).code, "/address", made.error().message);
        }
        return use_peer(world, std::move(client), {.transport = transport, .port = 0, .enet = {}});
    }
    if (!net::enet_supported()) {
        return param_error(code::kInvalidArgument, "/transport", "this build has no ENet");
    }
    auto client = std::make_shared<net::ENetPeer>();
    if (auto made = client->create_client(address, port); !made) {
        return param_error(Reply::failure(made.error()).code, "/address", made.error().message);
    }
    std::weak_ptr<net::ENetPeer> enet = client;
    return use_peer(world, std::move(client), {.transport = transport, .enet = std::move(enet)});
}

Reply net_close(Session& session, const json::Value& params) {
    world::World& world = session.world();
    net::Multiplayer& multiplayer = net::multiplayer(world);
    if (const json::Value* peer = params.find("peer"); peer != nullptr) {
        const int id = static_cast<int>(peer->as_int());
        if (!multiplayer.is_server()) {
            return param_error(code::kInvalidArgument, "/peer", "only the server drops peers");
        }
        const auto ids = multiplayer.peer_ids();
        if (std::ranges::find(ids, id) == ids.end()) {
            return param_error(code::kNotFound, "/peer",
                               "no peer " + std::to_string(id) + " is connected");
        }
        multiplayer.peer().disconnect_peer(id);
        json::Value out;
        out["dropped"] = id;
        return Reply::success(std::move(out));
    }
    multiplayer.peer().close();
    (void)multiplayer.set_peer(nullptr);
    network(world) = {};
    json::Value out;
    out["transport"] = "offline";
    return Reply::success(std::move(out));
}

// The fakes a session answers HTTP requests from, kept beside the world.
struct SessionHttp {
    net::HttpFakes fakes;
};
using SessionHttpHandle = std::shared_ptr<SessionHttp>;

SessionHttp* session_http(world::World& world) {
    auto* found = world.ecs().ctx().find<SessionHttpHandle>();
    return found != nullptr ? found->get() : nullptr;
}

json::Value record_json(const net::HttpRecord& record) {
    json::Value out;
    out["id"] = record.id;
    out["method"] = record.method;
    out["url"] = record.url;
    out["started_tick"] = record.started_tick;
    if (record.done) {
        out["status"] = record.status;
        if (!record.error.empty()) {
            out["error"] = record.error;
        }
        out["finished_tick"] = record.finished_tick;
        out["bytes"] = record.bytes;
    } else {
        out["pending"] = true;
    }
    return out;
}

Reply net_http(Session& session, const json::Value& /*params*/) {
    json::Array requests;
    for (const net::HttpRecord& record : net::http_requests(session.world())) {
        requests.push_back(record_json(record));
    }
    json::Array fakes;
    if (const SessionHttp* http = session_http(session.world()); http != nullptr) {
        for (const net::HttpFake& fake : http->fakes.fakes()) {
            json::Value entry;
            entry["url_prefix"] = fake.url_prefix;
            if (!fake.method.empty()) {
                entry["method"] = fake.method;
            }
            entry["status"] = fake.status;
            entry["bytes"] = fake.body.size();
            fakes.push_back(std::move(entry));
        }
    }
    json::Value out;
    out["requests"] = std::move(requests);
    out["fakes"] = std::move(fakes);
    return Reply::success(std::move(out));
}

Reply net_http_fake(Session& session, const json::Value& params) {
    SessionHttp* http = session_http(session.world());
    if (http == nullptr) {
        return Reply::failure(
            make_error(ErrorCode::NotFound, "this world answers no HTTP requests"));
    }
    if (const json::Value* clear = params.find("clear"); clear != nullptr && clear->as_bool()) {
        http->fakes.clear();
    }
    if (const json::Value* prefix = params.find("url_prefix"); prefix != nullptr) {
        net::HttpFake fake;
        fake.url_prefix = prefix->as_string();
        if (const json::Value* method = params.find("method"); method != nullptr) {
            fake.method = method->as_string();
        }
        if (const json::Value* status = params.find("status"); status != nullptr) {
            fake.status = static_cast<int>(status->as_int());
        }
        if (const json::Value* headers = params.find("headers"); headers != nullptr) {
            for (const auto& [name, value] : headers->as_object()) {
                fake.headers.emplace_back(name, value.as_string());
            }
        }
        if (const json::Value* body = params.find("body"); body != nullptr) {
            // Text as it is; any other JSON as JSON, with its content type.
            if (body->is_string()) {
                fake.body = body->as_string();
            } else {
                fake.body = json::write(*body, json::Style::Compact);
                fake.headers.emplace_back("Content-Type", "application/json");
            }
        }
        http->fakes.add(std::move(fake));
    } else if (params.find("clear") == nullptr) {
        return Reply::invalid_params({{"", R"(give "url_prefix", "clear" or both)"}});
    }
    json::Value out;
    out["fakes"] = http->fakes.fakes().size();
    return Reply::success(std::move(out));
}

Reply net_state(Session& session, const json::Value& params) {
    world::World& world = session.world();
    const net::Multiplayer& multiplayer = net::multiplayer(world);
    const Network& info = network(world);
    json::Value out;
    out["transport"] = info.transport;
    out["status"] = status_name(multiplayer.peer().connection_status());
    out["id"] = multiplayer.unique_id();
    out["server"] = multiplayer.is_server();
    if (info.port != 0) {
        out["port"] = info.port;
    }
    json::Array peers;
    for (const int id : multiplayer.peer_ids()) {
        peers.emplace_back(id);
    }
    out["peers"] = std::move(peers);
    if (const auto enet = info.enet.lock();
        enet != nullptr &&
        multiplayer.peer().connection_status() == net::ConnectionStatus::Connected) {
        json::Value rtt = json::Object{};
        for (const int id : multiplayer.peer_ids()) {
            if (const int ms = enet->round_trip_time(id); ms >= 0) {
                rtt[std::to_string(id)] = ms;
            }
        }
        if (!rtt.as_object().empty()) {
            out["round_trip_ms"] = std::move(rtt);
        }
    }
    if (const auto waiting = multiplayer.authenticating_peer_ids(); !waiting.empty()) {
        json::Array ids;
        for (const int id : waiting) {
            ids.emplace_back(id);
        }
        out["authenticating"] = std::move(ids);
    }
    if (const auto spawned = multiplayer.spawned(); !spawned.empty()) {
        json::Value by_id = json::Object{};
        for (const auto& [id, spawner] : spawned) {
            by_id[id] = spawner;
        }
        out["spawned"] = std::move(by_id);
    }
    if (const auto syncs = multiplayer.synchronizers(); !syncs.empty()) {
        json::Array ids;
        for (const std::string& id : syncs) {
            ids.emplace_back(id);
        }
        out["synchronizers"] = std::move(ids);
    }
    if (const auto predicted = multiplayer.predictions(); !predicted.empty()) {
        json::Value by_id = json::Object{};
        for (const net::PredictionStatus& status : predicted) {
            json::Value entry;
            entry["controller"] = status.controller;
            entry["pending"] = status.pending;
            entry["acked"] = static_cast<std::int64_t>(status.acked);
            entry["corrections"] = status.corrections;
            entry["error"] = std::round(status.error * 10000.0) / 10000.0;
            if (status.server_tick >= 0.0) {
                entry["server_tick"] = std::round(status.server_tick * 100.0) / 100.0;
            }
            by_id[status.entity] = std::move(entry);
        }
        out["predicted"] = std::move(by_id);
    }
    if (const json::Value* entities = params.find("authority"); entities != nullptr) {
        json::Value by_id = json::Object{};
        const json::Array& ids = entities->as_array();
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const std::string& id = ids[i].as_string();
            if (world.find(id) == entt::null) {
                return unknown_entity(world, id, "/authority/" + std::to_string(i));
            }
            by_id[id] = multiplayer.authority(id);
        }
        out["authority"] = std::move(by_id);
    }
    return Reply::success(std::move(out));
}

Reply net_rpc(Session& session, const json::Value& params) {
    world::World& world = session.world();
    net::Multiplayer& multiplayer = net::multiplayer(world);
    const std::string entity = params.find("entity")->as_string();
    const std::string method = params.find("method")->as_string();
    if (world.find(entity) == entt::null) {
        return unknown_entity(world, entity, "/entity");
    }
    if (!multiplayer.has_rpc(method)) {
        return param_error(code::kNotFound, "/method",
                           "no remote procedure " + quoted(method) +
                               " is registered; the game's code adds them with add_rpc");
    }
    if (session.dry_running()) {
        return Reply::success(json::Object{});
    }
    const json::Value* args = params.find("args");
    if (auto sent = multiplayer.rpc(entity, method, args != nullptr ? *args : json::Value{},
                                    int_param(params, "peer", net::kTargetPeerBroadcast));
        !sent) {
        return Reply::failure(sent.error());
    }
    return Reply::success(json::Object{});
}

// net.input: an input for an entity this peer predicts, as game code's Multiplayer::input.
Reply net_input(Session& session, const json::Value& params) {
    world::World& world = session.world();
    net::Multiplayer& multiplayer = net::multiplayer(world);
    const std::string entity = params.find("entity")->as_string();
    const entt::entity found = world.find(entity);
    if (found == entt::null) {
        return unknown_entity(world, entity, "/entity");
    }
    const auto* predict = world.ecs().try_get<world::NetPredict>(found);
    if (predict == nullptr) {
        return param_error(code::kInvalidArgument, "/entity",
                           quoted(entity) + " has no NetPredict to give inputs to");
    }
    if (!multiplayer.has_prediction(predict->function)) {
        return param_error(code::kNotFound, "/entity",
                           "its prediction function " + quoted(predict->function) +
                               " isn't registered; the game's code adds them with "
                               "add_prediction");
    }
    if (session.dry_running()) {
        return Reply::success(json::Object{});
    }
    const json::Value* input = params.find("input");
    auto number = multiplayer.input(entity, input != nullptr ? *input : json::Value{});
    if (!number) {
        return param_error(code::kInvalidArgument, "/entity", number.error().message);
    }
    json::Value out;
    out["input"] = static_cast<std::int64_t>(number.value());
    for (const net::PredictionStatus& status : multiplayer.predictions()) {
        if (status.entity == entity) {
            out["pending"] = status.pending;
        }
    }
    return Reply::success(std::move(out));
}

// net.rewind: a read command run with every NetRewind put back where a peer saw it.
Reply net_rewind(Session& session, const json::Value& params) {
    world::World& world = session.world();
    net::Multiplayer& multiplayer = net::multiplayer(world);
    if (!multiplayer.is_server()) {
        return Reply::failure(code::kInvalidArgument, "only the server keeps what to rewind");
    }
    const std::string name = params.find("command")->as_string();
    const Command* command = session.commands().find(name);
    if (command == nullptr) {
        return param_error(code::kNotFound, "/command", "no command " + quoted(name));
    }
    if (command->effect != Effect::Read) {
        return param_error(code::kInvalidArgument, "/command",
                           quoted(name) + " changes the world; rewind runs read commands only");
    }
    auto tick = static_cast<double>(world.tick());
    if (const json::Value* at = params.find("tick"); at != nullptr) {
        tick = at->as_double();
    } else if (const json::Value* peer = params.find("peer"); peer != nullptr) {
        tick = multiplayer.view_tick(static_cast<int>(peer->as_int()));
    }
    const json::Value* inner = params.find("params");
    Reply reply = Reply::success(json::Object{});
    const double used = multiplayer.rewind(tick, [&] {
        reply = session.call(name, inner != nullptr ? *inner : json::Value(json::Object{}));
    });
    if (!reply.ok) {
        return reply;
    }
    json::Value out;
    out["tick"] = std::round(used * 100.0) / 100.0;
    out["result"] = std::move(reply.value);
    return Reply::success(std::move(out));
}

} // namespace

void install_session_http(world::World& world, net::HttpSender network) {
    auto http = std::make_shared<SessionHttp>();
    // The fakes live as long as the world, which keeps the sender that reads them.
    net::install_http(world,
                      [http, sender = http->fakes.sender(std::move(network))](
                          net::HttpRequest request, std::function<void(net::HttpReply)> done) {
                          sender(std::move(request), std::move(done));
                      });
    world.ecs().ctx().insert_or_assign<SessionHttpHandle>(std::move(http));
}

void register_net_commands(Registry& registry) {
    using enum Capability;
    registry.add({
        .name = "net.http",
        .description = "Returns game code's HTTP requests (in flight, and the last 32 finished: "
                       "method, URL, status, error, ticks, bytes) and the fakes answering them.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({}),
        .handler = net_http,
    });
    json::Value fake_status = integer_property("The reply's status. Default: 200.", 100, 599);
    json::Value fake_headers = property("object", "The reply's headers, by name.");
    fake_headers["additionalProperties"]["type"] = "string";
    json::Value fake_body;
    fake_body["description"] = "The reply's body: a string as it is, other JSON as JSON.";
    json::Value fake_method = property("string", "Only this method. Default: any.");
    fake_method["enum"] = json::Array{"GET", "POST", "PUT", "PATCH", "DELETE", "HEAD"};
    registry.add({
        .name = "net.http_fake",
        .description = "Answers game code's HTTP requests whose URL starts with url_prefix with a "
                       "canned reply, the latest fake first, so playtests need no server; clear "
                       "drops the fakes first. Requests no fake answers go to the network only "
                       "with the network capability. Returns how many fakes there are.",
        .capabilities = {Run},
        .effect = Effect::Read,
        .params = params_schema({
            {"url_prefix", property("string", "e.g. \"https://api.example.com/scores\".")},
            {"method", std::move(fake_method)},
            {"status", std::move(fake_status)},
            {"headers", std::move(fake_headers)},
            {"body", std::move(fake_body)},
            {"clear", property("boolean", "Drop every fake first. Default: false.")},
        }),
        .handler = net_http_fake,
    });
    registry.add({
        .name = "net.host",
        .description =
            "Puts the world's multiplayer on the network as its server, peer 1. Returns the port.",
        .capabilities = {Run, Network},
        .effect = Effect::Read,
        .params = params_schema({
            {"transport", transport_property()},
            {"port", integer_property("0 picks a free one. Default: 0.", 0, kMaxPort)},
            {"max_clients", integer_property("ENet only. Default: 32.", 1, kMaxClients)},
            {"bind_address", property("string", R"(An IPv4 address or "*". Default: "*".)")},
            {"certificate", property("string", "WebSocket only: a PEM file; serves wss://.")},
            {"latency",
             integer_property("local only: ticks each packet takes. Default: 0.", 0, kMaxLatency)},
            {"loss", loss_property()},
            {"key", property("string", "The certificate's PEM private key file.")},
        }),
        .handler = net_host,
    });
    registry.add({
        .name = "net.join",
        .description = "Connects the world's multiplayer to a server; connected once steps have "
                       "polled the answer (net.state).",
        .capabilities = {Run, Network},
        .effect = Effect::Read,
        .params = params_schema(
            {
                {"transport", transport_property()},
                {"address", property("string", "Default: \"127.0.0.1\".")},
                {"port", integer_property("The server's port.", 1, kMaxPort)},
                {"path", property("string", "WebSocket only. Default: \"/\".")},
                {"tls", property("string", R"(WebSocket only: wss://, trusting "system" )"
                                           R"(certificates, a PEM file's or "any".)")},
                {"id", integer_property("local only: the client's ID. Default: the next free, "
                                        "from 2.",
                                        2, std::numeric_limits<std::int32_t>::max())},
            },
            {"port"}),
        .handler = net_join,
    });
    registry.add({
        .name = "net.close",
        .description = "Closes the connection and goes back offline, or on a server drops one "
                       "peer.",
        .capabilities = {Run, Network},
        .effect = Effect::Read,
        .params =
            params_schema({{"peer", integer_property("A peer to drop.", 2,
                                                     std::numeric_limits<std::int32_t>::max())}}),
        .handler = net_close,
    });
    json::Value authority = property("array", "Entity IDs whose authority to return.");
    authority["items"]["type"] = "string";
    registry.add({
        .name = "net.state",
        .description = "Returns the world's multiplayer: transport, status, its ID, the peers, "
                       "what spawners spawned and synchronizers replicate, and the predicted "
                       "entities: controller, inputs pending and acked, corrections and the "
                       "last error.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema({{"authority", std::move(authority)}}),
        .handler = net_state,
    });
    json::Value args;
    args["description"] = "One JSON value of arguments. Default: null.";
    registry.add({
        .name = "net.rpc",
        .description = "Calls a remote procedure the game's code registered on an entity.",
        .capabilities = {Run, Network},
        .effect = Effect::Edit,
        .params = params_schema(
            {
                {"entity", property("string", "The entity's ID.")},
                {"method", property("string", "The procedure's name.")},
                {"args", std::move(args)},
                {"peer", property("integer", "0 for all, minus an ID for all but it. Default: 0.")},
            },
            {"entity", "method"}),
        .handler = net_rpc,
    });
    json::Value input;
    input["description"] = "The input, one JSON value the prediction function reads, such as "
                           "{\"move\": [1, 0]}. Default: null.";
    registry.add({
        .name = "net.input",
        .description = "Gives an entity with a NetPredict an input for this tick, as its game "
                       "code would: its controller runs it at once and sends it to the server, "
                       "which runs it too. Returns the input's number and how many wait for the "
                       "server's answer.",
        .capabilities = {Run, Network},
        .effect = Effect::Edit,
        .params = params_schema(
            {{"entity", property("string", "The entity's ID.")}, {"input", std::move(input)}},
            {"entity"}),
        .handler = net_input,
    });
    json::Value rewound_params = property("object", "Its params. Default: {}.");
    registry.add({
        .name = "net.rewind",
        .description =
            "On the server, runs a read command (such as physics.raycast) with every NetRewind "
            "put back where a peer saw it, as lag compensation checks that peer's shot. Returns "
            "the server tick used and the command's result.",
        .capabilities = {Read},
        .effect = Effect::Read,
        .params = params_schema(
            {{"command", property("string", "The read command, such as \"physics.raycast\".")},
             {"params", std::move(rewound_params)},
             {"peer", property("integer", "Rewind to what this peer shows. Default: now.")},
             {"tick", property("number", "Or rewind to this server tick.")}},
            {"command"}),
        .handler = net_rewind,
    });
}

} // namespace slash::command
