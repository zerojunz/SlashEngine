// WebRTC on the web: the browser's RTCPeerConnection and RTCDataChannel, whose events wait in
// lists that poll() takes them from.
#include "webrtc_internal.hpp"

#if defined(__EMSCRIPTEN__)
#include "slash/core/json.hpp"

#include <array>
#include <cstdlib>
#include <emscripten/em_js.h>
#include <string>
#include <utility>

// NOLINTBEGIN
// clang-format off
EM_JS_DEPS(slash_rtc, "$UTF8ToString,$stringToNewUTF8");
EM_JS(int, slash_rtc_create, (const char* configuration), {
    const all = globalThis.slashRtc ||
                (globalThis.slashRtc = {next: 1, connections: new Map(), channels: new Map()});
    if (typeof RTCPeerConnection === "undefined") {
        return 0;
    }
    let pc;
    try {
        pc = new RTCPeerConnection(JSON.parse(UTF8ToString(configuration)));
    } catch (e) {
        return 0;
    }
    const id = all.next++;
    const entry = {pc: pc, events: []};
    all.addChannel = all.addChannel || function(channel) {
        const cid = all.next++;
        const record = {channel: channel, messages: []};
        channel.binaryType = "arraybuffer";
        channel.onmessage = (event) => {
            if (event.data instanceof ArrayBuffer) {
                record.messages.push({text: false, data: new Uint8Array(event.data)});
            } else if (typeof event.data === "string") {
                record.messages.push({text: true, data: new TextEncoder().encode(event.data)});
            }
        };
        all.channels.set(cid, record);
        return cid;
    };
    pc.onicecandidate = (event) => {
        if (event.candidate && event.candidate.candidate) {
            entry.events.push({kind: "candidate", media: event.candidate.sdpMid || "0",
                               index: event.candidate.sdpMLineIndex || 0,
                               name: event.candidate.candidate});
        }
    };
    pc.ondatachannel = (event) => {
        entry.events.push({kind: "channel", channel: all.addChannel(event.channel)});
    };
    all.connections.set(id, entry);
    return id;
});
EM_JS(char*, slash_rtc_next_event, (int id), {
    const entry = globalThis.slashRtc && globalThis.slashRtc.connections.get(id);
    if (!entry || entry.events.length === 0) {
        return 0;
    }
    return stringToNewUTF8(JSON.stringify(entry.events.shift()));
});
EM_JS(void, slash_rtc_offer, (int id), {
    const entry = globalThis.slashRtc && globalThis.slashRtc.connections.get(id);
    if (!entry) {
        return;
    }
    entry.pc.createOffer().then((offer) => {
        entry.events.push({kind: "description", type: offer.type, sdp: offer.sdp});
    }).catch((error) => {
        entry.events.push({kind: "error", message: String(error)});
    });
});
EM_JS(void, slash_rtc_set_description, (int id, int local, const char* type, const char* sdp), {
    const entry = globalThis.slashRtc && globalThis.slashRtc.connections.get(id);
    if (!entry) {
        return;
    }
    const description = {type: UTF8ToString(type), sdp: UTF8ToString(sdp)};
    const pc = entry.pc;
    const set = local ? pc.setLocalDescription(description) : pc.setRemoteDescription(description);
    set.then(() => {
        if (!local && description.type === "offer") {
            return pc.createAnswer().then((answer) => {
                entry.events.push({kind: "description", type: answer.type, sdp: answer.sdp});
            });
        }
        return undefined;
    }).catch((error) => {
        entry.events.push({kind: "error", message: String(error)});
    });
});
EM_JS(void, slash_rtc_add_candidate, (int id, const char* media, int index, const char* name), {
    const entry = globalThis.slashRtc && globalThis.slashRtc.connections.get(id);
    if (!entry) {
        return;
    }
    entry.pc.addIceCandidate({candidate: UTF8ToString(name), sdpMid: UTF8ToString(media),
                              sdpMLineIndex: index}).catch(() => {});
});
// The connection's, gathering and signaling states as the enums in webrtc.hpp number them.
EM_JS(void, slash_rtc_states, (int id, int* out), {
    const entry = globalThis.slashRtc && globalThis.slashRtc.connections.get(id);
    if (!entry) {
        HEAP32[out >> 2] = 5;
        HEAP32[(out >> 2) + 1] = 0;
        HEAP32[(out >> 2) + 2] = 5;
        return;
    }
    const pc = entry.pc;
    const connections = ["new", "connecting", "connected", "disconnected", "failed", "closed"];
    // Browsers without connectionState (Firefox before 113) report ICE's.
    const ice = {new: "new", checking: "connecting", connected: "connected",
                 completed: "connected", disconnected: "disconnected", failed: "failed",
                 closed: "closed"};
    const connection = pc.connectionState || ice[pc.iceConnectionState] || "new";
    HEAP32[out >> 2] = Math.max(0, connections.indexOf(connection));
    HEAP32[(out >> 2) + 1] = Math.max(0, ["new", "gathering", "complete"].indexOf(
        pc.iceGatheringState));
    HEAP32[(out >> 2) + 2] = Math.max(0, ["stable", "have-local-offer", "have-remote-offer",
        "have-local-pranswer", "have-remote-pranswer", "closed"].indexOf(pc.signalingState));
});
EM_JS(void, slash_rtc_close, (int id), {
    const all = globalThis.slashRtc;
    const entry = all && all.connections.get(id);
    if (!entry) {
        return;
    }
    entry.pc.onicecandidate = entry.pc.ondatachannel = null;
    entry.pc.close();
    all.connections.delete(id);
});
EM_JS(int, slash_rtc_create_channel, (int id, const char* label, const char* options), {
    const all = globalThis.slashRtc;
    const entry = all && all.connections.get(id);
    if (!entry) {
        return 0;
    }
    try {
        return all.addChannel(entry.pc.createDataChannel(UTF8ToString(label),
                                                         JSON.parse(UTF8ToString(options))));
    } catch (e) {
        return 0;
    }
});
EM_JS(char*, slash_rtc_channel_info, (int cid), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (!record) {
        return 0;
    }
    const c = record.channel;
    const life = c.maxPacketLifeTime === undefined ? c.maxRetransmitTime : c.maxPacketLifeTime;
    return stringToNewUTF8(JSON.stringify({
        label: c.label, protocol: c.protocol, id: c.id === null ? -1 : c.id,
        ordered: c.ordered, negotiated: c.negotiated,
        life: life === null || life === undefined ? -1 : life,
        retransmits: c.maxRetransmits === null || c.maxRetransmits === undefined
                         ? -1 : c.maxRetransmits}));
});
EM_JS(int, slash_rtc_channel_state, (int cid), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (!record) {
        return 3;
    }
    return Math.max(0, ["connecting", "open", "closing", "closed"].indexOf(
        record.channel.readyState));
});
// The next message's size, whether it is text in info, or -1 for none.
EM_JS(int, slash_rtc_channel_peek, (int cid, int* info), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (!record || record.messages.length === 0) {
        return -1;
    }
    HEAP32[info >> 2] = record.messages[0].text ? 1 : 0;
    return record.messages[0].data.length;
});
EM_JS(void, slash_rtc_channel_take, (int cid, unsigned char* out), {
    const record = globalThis.slashRtc.channels.get(cid);
    HEAPU8.set(record.messages.shift().data, out);
});
EM_JS(int, slash_rtc_channel_send, (int cid, const unsigned char* data, int size, int text), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (!record || record.channel.readyState !== "open") {
        return 1;
    }
    const bytes = HEAPU8.slice(data, data + size);
    try {
        record.channel.send(text ? new TextDecoder().decode(bytes) : bytes.buffer);
    } catch (e) {
        return 1;
    }
    return 0;
});
EM_JS(int, slash_rtc_channel_buffered, (int cid), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    return record ? record.channel.bufferedAmount : 0;
});
EM_JS(void, slash_rtc_channel_close, (int cid), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (record) {
        record.channel.close();
    }
});
EM_JS(void, slash_rtc_channel_forget, (int cid), {
    const record = globalThis.slashRtc && globalThis.slashRtc.channels.get(cid);
    if (record) {
        record.channel.onmessage = null;
        globalThis.slashRtc.channels.delete(cid);
    }
});
// clang-format on
// NOLINTEND

namespace slash::net {
namespace {

// Takes a string the browser made with malloc.
std::string take(char* text) {
    std::string out = text != nullptr ? std::string(text) : std::string();
    std::free(text); // NOLINT(cppcoreguidelines-no-malloc)
    return out;
}

class BrowserConnection final : public WebRtcPeerConnection::Impl, public DataChannelBackend {
public:
    BrowserConnection() = default;
    ~BrowserConnection() override { close(); }
    BrowserConnection(const BrowserConnection&) = delete;
    BrowserConnection& operator=(const BrowserConnection&) = delete;

    Result<void> initialize(const WebRtcConfiguration& configuration) override {
        close();
        json::Value config;
        json::Value& servers = config["iceServers"];
        servers = json::Value(json::Array{});
        for (const IceServer& server : configuration.ice_servers) {
            json::Value entry;
            json::Value& urls = entry["urls"];
            urls = json::Value(json::Array{});
            for (const std::string& url : server.urls) {
                urls.push_back(json::Value(url));
            }
            if (!server.username.empty()) {
                entry["username"] = json::Value(server.username);
                entry["credential"] = json::Value(server.credential);
            }
            servers.push_back(std::move(entry));
        }
        id_ = slash_rtc_create(json::write(config, json::Style::Compact).c_str());
        if (id_ == 0) {
            return make_error(ErrorCode::PlatformFailure, "the browser has no RTCPeerConnection");
        }
        return {};
    }

    Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view label, const DataChannelOptions& options) override {
        if (auto started = ensure(); !started) {
            return started.error();
        }
        json::Value init;
        init["ordered"] = json::Value(options.ordered);
        if (options.max_packet_life_time >= 0) {
            init["maxPacketLifeTime"] =
                json::Value(static_cast<std::int64_t>(options.max_packet_life_time));
        }
        if (options.max_retransmits >= 0) {
            init["maxRetransmits"] =
                json::Value(static_cast<std::int64_t>(options.max_retransmits));
        }
        init["protocol"] = json::Value(options.protocol);
        if (options.negotiated) {
            init["negotiated"] = json::Value(true);
            init["id"] = json::Value(static_cast<std::int64_t>(options.id));
        }
        const int handle = slash_rtc_create_channel(
            id_, std::string(label).c_str(), json::write(init, json::Style::Compact).c_str());
        if (handle == 0) {
            return make_error(ErrorCode::InvalidArgument, "the browser refused the data channel");
        }
        return std::make_shared<WebRtcDataChannel>(adopt(handle));
    }

    Result<void> create_offer() override {
        if (auto started = ensure(); !started) {
            return started;
        }
        slash_rtc_offer(id_);
        return {};
    }

    Result<void> set_local_description(std::string_view type, std::string_view sdp) override {
        return set_description(true, type, sdp);
    }

    Result<void> set_remote_description(std::string_view type, std::string_view sdp) override {
        return set_description(false, type, sdp);
    }

    Result<void> add_ice_candidate(std::string_view media, int index,
                                   std::string_view name) override {
        if (auto started = ensure(); !started) {
            return started;
        }
        slash_rtc_add_candidate(id_, std::string(media).c_str(), index, std::string(name).c_str());
        return {};
    }

    void poll() override {
        if (id_ == 0) {
            return;
        }
        while (true) {
            const std::string text = take(slash_rtc_next_event(id_));
            if (text.empty()) {
                break;
            }
            auto parsed = json::parse(text);
            if (!parsed) {
                continue;
            }
            const json::Value& event = parsed.value();
            const std::string& kind = event.find("kind")->as_string();
            if (kind == "description" && on_session_description) {
                on_session_description(event.find("type")->as_string(),
                                       event.find("sdp")->as_string());
            } else if (kind == "candidate" && on_ice_candidate) {
                on_ice_candidate(event.find("media")->as_string(),
                                 static_cast<int>(event.find("index")->as_int()),
                                 event.find("name")->as_string());
            } else if (kind == "channel") {
                auto channel = adopt(static_cast<int>(event.find("channel")->as_int()));
                if (on_data_channel) {
                    on_data_channel(std::make_shared<WebRtcDataChannel>(channel));
                }
            }
        }
        for (const auto& channel : channels_) {
            refresh(*channel);
        }
    }

    void close() override {
        for (const auto& channel : channels_) {
            channel->ready = WebRtcDataChannel::ReadyState::Closed;
            channel->backend = nullptr;
            slash_rtc_channel_forget(channel->handle);
        }
        channels_.clear();
        if (id_ != 0) {
            slash_rtc_close(id_);
            id_ = 0;
            closed_ = true;
        }
    }

    [[nodiscard]] WebRtcPeerConnection::ConnectionState connection_state() const override {
        return static_cast<WebRtcPeerConnection::ConnectionState>(states().at(0));
    }
    [[nodiscard]] WebRtcPeerConnection::GatheringState gathering_state() const override {
        return static_cast<WebRtcPeerConnection::GatheringState>(states().at(1));
    }
    [[nodiscard]] WebRtcPeerConnection::SignalingState signaling_state() const override {
        return static_cast<WebRtcPeerConnection::SignalingState>(states().at(2));
    }

    Result<void> send_message(WebRtcDataChannel::State& channel,
                              std::span<const std::uint8_t> message, bool text) override {
        if (slash_rtc_channel_send(channel.handle, message.data(), static_cast<int>(message.size()),
                                   text ? 1 : 0) != 0) {
            return make_error(ErrorCode::InvalidArgument, "the data channel didn't send");
        }
        return {};
    }

    void close_channel(WebRtcDataChannel::State& channel) override {
        slash_rtc_channel_close(channel.handle);
        refresh(channel);
    }

    [[nodiscard]] std::size_t
    buffered_amount(const WebRtcDataChannel::State& channel) const override {
        return static_cast<std::size_t>(slash_rtc_channel_buffered(channel.handle));
    }

private:
    Result<void> ensure() {
        if (id_ != 0) {
            return {};
        }
        if (closed_) {
            return make_error(ErrorCode::InvalidArgument, "the connection is closed");
        }
        return initialize({});
    }

    Result<void> set_description(bool local, std::string_view type, std::string_view sdp) {
        if (auto started = ensure(); !started) {
            return started;
        }
        slash_rtc_set_description(id_, local ? 1 : 0, std::string(type).c_str(),
                                  std::string(sdp).c_str());
        return {};
    }

    [[nodiscard]] std::array<int, 3> states() const {
        std::array<int, 3> out{5, 0, 5};
        if (id_ != 0) {
            slash_rtc_states(id_, out.data());
        }
        return out;
    }

    std::shared_ptr<WebRtcDataChannel::State> adopt(int handle) {
        auto channel = std::make_shared<WebRtcDataChannel::State>();
        channel->handle = handle;
        channel->backend = this;
        auto info = json::parse(take(slash_rtc_channel_info(handle)));
        if (info) {
            const json::Value& value = info.value();
            channel->label = value.find("label")->as_string();
            channel->protocol = value.find("protocol")->as_string();
            channel->id = static_cast<int>(value.find("id")->as_int());
            channel->ordered = value.find("ordered")->as_bool();
            channel->negotiated = value.find("negotiated")->as_bool();
            channel->max_packet_life_time = static_cast<int>(value.find("life")->as_int());
            channel->max_retransmits = static_cast<int>(value.find("retransmits")->as_int());
        }
        channels_.push_back(channel);
        refresh(*channel);
        return channel;
    }

    // Takes the channel's state and messages from the browser.
    static void refresh(WebRtcDataChannel::State& channel) {
        channel.ready =
            static_cast<WebRtcDataChannel::ReadyState>(slash_rtc_channel_state(channel.handle));
        std::array<int, 1> info{};
        while (true) {
            const int size = slash_rtc_channel_peek(channel.handle, info.data());
            if (size < 0) {
                break;
            }
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
            slash_rtc_channel_take(channel.handle, bytes.data());
            channel.receive(std::move(bytes), info[0] != 0);
        }
        if (channel.id < 0) {
            auto info_text = json::parse(take(slash_rtc_channel_info(channel.handle)));
            if (info_text) {
                channel.id = static_cast<int>(info_text.value().find("id")->as_int());
            }
        }
    }

    int id_ = 0;
    bool closed_ = false;
    std::vector<std::shared_ptr<WebRtcDataChannel::State>> channels_;
};

} // namespace

bool webrtc_supported() {
    return true;
}

std::unique_ptr<WebRtcPeerConnection::Impl> make_webrtc_backend() {
    return std::make_unique<BrowserConnection>();
}

} // namespace slash::net
#endif
