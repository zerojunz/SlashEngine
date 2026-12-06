// WebRTC natively: ICE (RFC 8445) over one UDP socket with host, server-reflexive and
// peer-reflexive candidates, DTLS 1.2 (RFC 6347) by Mbed TLS keyed to the descriptions'
// fingerprints, SCTP (RFC 8261) by usrsctp, and the data channel establishment protocol
// (RFC 8832) on top.
#include "webrtc_internal.hpp"

#if SLASH_NET_WEBRTC
#include "stun.hpp"

#include "slash/net/tls.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <enet/enet.h>
#include <map>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mutex>
#include <optional>
#include <psa/crypto.h>
#include <set>
#include <usrsctp.h>
#include <utility>
#endif

namespace slash::net {

#if SLASH_NET_WEBRTC

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

constexpr std::uint16_t kSctpPort = 5000;
constexpr std::uint32_t kPpidControl = 50;
constexpr std::uint32_t kPpidString = 51;
constexpr std::uint32_t kPpidBinaryPartial = 52;
constexpr std::uint32_t kPpidBinary = 53;
constexpr std::uint32_t kPpidStringPartial = 54;
constexpr std::uint32_t kPpidStringEmpty = 56;
constexpr std::uint32_t kPpidBinaryEmpty = 57;
constexpr std::uint8_t kDcepOpen = 0x03;
constexpr std::uint8_t kDcepAck = 0x02;
constexpr std::uint16_t kSctpStreams = 1024;
// DTLS datagrams fit in IPv6's least MTU (1,280 bytes, less IPv6's and UDP's headers), and SCTP
// packets fit in them with a record's 37 bytes of AES-GCM framing.
constexpr std::uint16_t kDtlsMtu = 1232;
constexpr std::uint32_t kSctpMtu = 1188;
constexpr std::size_t kDatagram = 65536;

// How often checks repeat, how many a pair gets, and how long ICE may take.
constexpr milliseconds kCheckInterval{100};
constexpr int kCheckAttempts = 60;
constexpr milliseconds kServerInterval{500};
constexpr int kServerAttempts = 5;
constexpr milliseconds kConsentInterval{2500};
constexpr milliseconds kConnectTimeout{30000};
constexpr milliseconds kDisconnectAfter{10000};
constexpr milliseconds kFailAfter{30000};

constexpr std::uint32_t kTypeHost = 126;
constexpr std::uint32_t kTypePeerReflexive = 110;
constexpr std::uint32_t kTypeServerReflexive = 100;

std::uint32_t candidate_priority(std::uint32_t type, std::uint32_t local) {
    return (type << 24U) | (local << 8U) | 255U;
}

std::uint32_t swap32(std::uint32_t value) {
    return ((value & 0xFFU) << 24U) | ((value & 0xFF00U) << 8U) | ((value >> 8U) & 0xFF00U) |
           (value >> 24U);
}

// SCTP's payload protocol IDs travel in network order.
std::uint32_t network32(std::uint32_t value) {
    const std::uint32_t probe = 1;
    std::uint8_t first = 0;
    std::memcpy(&first, &probe, 1);
    return first == 1 ? swap32(value) : value;
}

std::string address_text(std::uint32_t host) {
    return std::to_string(host >> 24U) + "." + std::to_string((host >> 16U) & 0xFFU) + "." +
           std::to_string((host >> 8U) & 0xFFU) + "." + std::to_string(host & 0xFFU);
}

std::optional<std::uint32_t> parse_ipv4(std::string_view text) {
    std::uint32_t host = 0;
    int parts = 0;
    while (!text.empty()) {
        const std::size_t dot = text.find('.');
        const std::string_view part = text.substr(0, dot);
        unsigned value = 0;
        const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (error != std::errc{} || end != part.data() + part.size() || part.empty() ||
            value > 255) {
            return std::nullopt;
        }
        host = (host << 8U) | value;
        ++parts;
        text = dot == std::string_view::npos ? std::string_view{} : text.substr(dot + 1);
    }
    return parts == 4 ? std::optional<std::uint32_t>(host) : std::nullopt;
}

ENetAddress to_enet(const stun::Address& address) {
    ENetAddress out{};
    out.host = ENET_HOST_TO_NET_32(address.host);
    out.port = address.port;
    return out;
}

stun::Address from_enet(const ENetAddress& address) {
    return stun::Address{ENET_NET_TO_HOST_32(address.host), address.port};
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    while (true) {
        const std::size_t at = text.find(separator);
        if (at == std::string_view::npos) {
            if (!text.empty()) {
                parts.push_back(text);
            }
            return parts;
        }
        if (at > 0) {
            parts.push_back(text.substr(0, at));
        }
        text = text.substr(at + 1);
    }
}

bool starts_with(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

bool same_text(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

bool start_enet() {
    static const bool initialized = enet_initialize() == 0;
    return initialized;
}

// --- usrsctp, shared by every connection in the program ---

class NativeConnection;

std::recursive_mutex& sctp_mutex() {
    static std::recursive_mutex mutex;
    return mutex;
}

std::set<NativeConnection*>& sctp_connections() {
    static std::set<NativeConnection*> connections;
    return connections;
}

int sctp_output(void* address, void* buffer, std::size_t length, std::uint8_t /*tos*/,
                std::uint8_t /*set_df*/);

// Starts usrsctp once, with no threads: connections' polls run its timers.
void start_sctp() {
    static const bool started = [] {
        usrsctp_init_nothreads(0, &sctp_output, nullptr);
        usrsctp_sysctl_set_sctp_ecn_enable(0);
        usrsctp_sysctl_set_sctp_pr_enable(1);
        usrsctp_sysctl_set_sctp_delayed_sack_time_default(20);
        usrsctp_sysctl_set_sctp_init_rto_max_default(10000);
        usrsctp_sysctl_set_sctp_rto_max_default(10000);
        usrsctp_sysctl_set_sctp_sendspace(1024 * 1024);
        usrsctp_sysctl_set_sctp_recvspace(1024 * 1024);
        return true;
    }();
    (void)started;
}

// Runs usrsctp's timers for the time since the last call.
void tick_sctp() {
    static Clock::time_point last = Clock::now();
    const Clock::time_point now = Clock::now();
    const auto elapsed = std::chrono::duration_cast<milliseconds>(now - last).count();
    if (elapsed > 0) {
        last += milliseconds(elapsed);
        usrsctp_handle_timers(static_cast<std::uint32_t>(elapsed));
    }
}

// --- one connection ---

class NativeConnection final : public WebRtcPeerConnection::Impl, public DataChannelBackend {
public:
    NativeConnection() {
        mbedtls_entropy_init(&entropy_);
        mbedtls_ctr_drbg_init(&random_);
        mbedtls_x509_crt_init(&certificate_);
        mbedtls_pk_init(&key_);
        mbedtls_ssl_init(&ssl_);
        mbedtls_ssl_config_init(&dtls_config_);
    }

    ~NativeConnection() override {
        shut();
        mbedtls_ssl_free(&ssl_);
        mbedtls_ssl_config_free(&dtls_config_);
        mbedtls_pk_free(&key_);
        mbedtls_x509_crt_free(&certificate_);
        mbedtls_ctr_drbg_free(&random_);
        mbedtls_entropy_free(&entropy_);
    }

    NativeConnection(const NativeConnection&) = delete;
    NativeConnection& operator=(const NativeConnection&) = delete;

    Result<void> initialize(const WebRtcConfiguration& configuration) override {
        const std::lock_guard lock(sctp_mutex());
        shut();
        reset_state();
        if (!start_enet()) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: sockets didn't start");
        }
        if (psa_crypto_init() != PSA_SUCCESS) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: PSA crypto didn't start");
        }
        if (mbedtls_ctr_drbg_seed(&random_, mbedtls_entropy_func, &entropy_, nullptr, 0) != 0) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: no random numbers");
        }
        // The DTLS certificate, which the descriptions' fingerprints name.
        auto made =
            generate_self_signed_certificate("CN=WebRTC", "20240101000000", "20440101000000");
        if (!made) {
            return made.error();
        }
        const SelfSignedCertificate& pem = made.value();
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
        if (mbedtls_x509_crt_parse(&certificate_,
                                   reinterpret_cast<const unsigned char*>(pem.certificate.c_str()),
                                   pem.certificate.size() + 1) != 0 ||
            mbedtls_pk_parse_key(
                &key_, reinterpret_cast<const unsigned char*>(pem.private_key.c_str()),
                pem.private_key.size() + 1, nullptr, 0, mbedtls_ctr_drbg_random, &random_) != 0) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: no certificate");
        }
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
        std::array<unsigned char, 32> digest{};
        (void)mbedtls_sha256(certificate_.raw.p, certificate_.raw.len, digest.data(), 0);
        fingerprint_ = fingerprint_text(digest);

        socket_ = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        if (socket_ == ENET_SOCKET_NULL) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: no UDP socket");
        }
        enet_socket_set_option(socket_, ENET_SOCKOPT_NONBLOCK, 1);
        enet_socket_set_option(socket_, ENET_SOCKOPT_RCVBUF, 1 << 18);
        enet_socket_set_option(socket_, ENET_SOCKOPT_SNDBUF, 1 << 18);
        ENetAddress any{};
        any.host = ENET_HOST_ANY;
        any.port = 0;
        ENetAddress bound{};
        if (enet_socket_bind(socket_, &any) != 0 || enet_socket_get_address(socket_, &bound) != 0) {
            return make_error(ErrorCode::PlatformFailure, "WebRTC: the UDP socket didn't bind");
        }
        local_port_ = bound.port;

        local_ufrag_ = random_text(8);
        local_pwd_ = random_text(24);
        tiebreaker_ = random64();
        session_id_ = std::to_string(random64() >> 2U);
        for (const IceServer& server : configuration.ice_servers) {
            for (const std::string& url : server.urls) {
                add_stun_server(url);
            }
        }
        initialized_ = true;
        return {};
    }

    Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view label, const DataChannelOptions& options) override {
        if (auto started = ensure_initialized(); !started) {
            return started.error();
        }
        if (state_ == WebRtcPeerConnection::ConnectionState::Closed) {
            return make_error(ErrorCode::InvalidArgument, "the connection is closed");
        }
        const std::lock_guard lock(sctp_mutex());
        auto channel = std::make_shared<WebRtcDataChannel::State>();
        channel->label = std::string(label);
        channel->protocol = options.protocol;
        channel->ordered = options.ordered;
        channel->max_packet_life_time = options.max_packet_life_time;
        channel->max_retransmits = options.max_retransmits;
        channel->negotiated = options.negotiated;
        channel->backend = this;
        if (options.negotiated) {
            if (channel_on(options.id) != nullptr) {
                return make_error(ErrorCode::InvalidArgument,
                                  "data channel id " + std::to_string(options.id) + " is taken");
            }
            channel->id = options.id;
        }
        channels_.push_back(channel);
        if (dtls_role_known_) {
            assign_ids();
        }
        if (sctp_up_) {
            open_channel(*channel);
        }
        return std::make_shared<WebRtcDataChannel>(channel);
    }

    Result<void> create_offer() override {
        if (auto started = ensure_initialized(); !started) {
            return started.error();
        }
        if (signaling_ != WebRtcPeerConnection::SignalingState::Stable || remote_known_) {
            return make_error(ErrorCode::InvalidArgument, "an offer is made once, when stable");
        }
        controlling_ = true;
        pending_descriptions_.emplace_back("offer", description("actpass"));
        return {};
    }

    Result<void> set_local_description(std::string_view type, std::string_view /*sdp*/) override {
        if (auto started = ensure_initialized(); !started) {
            return started.error();
        }
        if (type == "offer") {
            if (signaling_ != WebRtcPeerConnection::SignalingState::Stable) {
                return make_error(ErrorCode::InvalidArgument, "an offer can't be set now");
            }
            signaling_ = WebRtcPeerConnection::SignalingState::HaveLocalOffer;
        } else {
            if (signaling_ != WebRtcPeerConnection::SignalingState::HaveRemoteOffer) {
                return make_error(ErrorCode::InvalidArgument,
                                  "an answer is set after the other side's offer");
            }
            signaling_ = WebRtcPeerConnection::SignalingState::Stable;
        }
        start_gathering();
        return {};
    }

    Result<void> set_remote_description(std::string_view type, std::string_view sdp) override {
        if (auto started = ensure_initialized(); !started) {
            return started.error();
        }
        const bool offer = type == "offer";
        if (offer && signaling_ != WebRtcPeerConnection::SignalingState::Stable) {
            return make_error(ErrorCode::InvalidArgument, "an offer can't be taken now");
        }
        if (!offer && signaling_ != WebRtcPeerConnection::SignalingState::HaveLocalOffer) {
            return make_error(ErrorCode::InvalidArgument,
                              "an answer is taken after this side's offer");
        }
        if (remote_known_) {
            return make_error(ErrorCode::InvalidArgument,
                              "this connection already has the other side's description");
        }
        std::vector<std::string> candidates;
        std::string setup;
        bool application = false;
        for (std::string_view line : split(sdp, '\n')) {
            if (!line.empty() && line.back() == '\r') {
                line.remove_suffix(1);
            }
            if (starts_with(line, "m=")) {
                application = application || starts_with(line, "m=application");
            } else if (starts_with(line, "a=ice-ufrag:")) {
                remote_ufrag_ = std::string(line.substr(12));
            } else if (starts_with(line, "a=ice-pwd:")) {
                remote_pwd_ = std::string(line.substr(10));
            } else if (starts_with(line, "a=fingerprint:")) {
                const auto parts = split(line.substr(14), ' ');
                if (parts.size() == 2 && same_text(parts[0], "sha-256")) {
                    remote_fingerprint_ = std::string(parts[1]);
                }
            } else if (starts_with(line, "a=setup:")) {
                setup = std::string(line.substr(8));
            } else if (starts_with(line, "a=mid:") && !mid_known_) {
                mid_ = std::string(line.substr(6));
                mid_known_ = true;
            } else if (starts_with(line, "a=sctp-port:")) {
                unsigned port = 0;
                const std::string_view text = line.substr(12);
                std::from_chars(text.data(), text.data() + text.size(), port);
                remote_sctp_port_ =
                    port > 0 && port < 65536 ? static_cast<std::uint16_t>(port) : kSctpPort;
            } else if (starts_with(line, "a=candidate:")) {
                candidates.emplace_back(line.substr(2));
            }
        }
        if (!application || remote_ufrag_.empty() || remote_pwd_.empty() ||
            remote_fingerprint_.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the description has no data channel media, ICE credentials or "
                              "SHA-256 fingerprint");
        }
        remote_known_ = true;
        remote_set_at_ = Clock::now();
        // The answerer takes the DTLS client's part unless the offer insists on it.
        if (offer) {
            controlling_ = false;
            dtls_client_ = setup != "active";
            signaling_ = WebRtcPeerConnection::SignalingState::HaveRemoteOffer;
            pending_descriptions_.emplace_back("answer",
                                               description(dtls_client_ ? "active" : "passive"));
        } else {
            dtls_client_ = setup == "passive";
            signaling_ = WebRtcPeerConnection::SignalingState::Stable;
        }
        dtls_role_known_ = true;
        assign_ids();
        state_ = WebRtcPeerConnection::ConnectionState::Connecting;
        for (const std::string& candidate : candidates) {
            add_remote_candidate(candidate);
        }
        return {};
    }

    Result<void> add_ice_candidate(std::string_view /*media*/, int /*index*/,
                                   std::string_view name) override {
        if (auto started = ensure_initialized(); !started) {
            return started.error();
        }
        if (name.empty()) {
            return {}; // the end of the other side's candidates
        }
        if (!add_remote_candidate(name)) {
            return make_error(ErrorCode::InvalidArgument,
                              "the candidate isn't an IPv4 UDP candidate: " + std::string(name));
        }
        return {};
    }

    void poll() override {
        if (!initialized_ || state_ == WebRtcPeerConnection::ConnectionState::Closed) {
            deliver();
            return;
        }
        const std::lock_guard lock(sctp_mutex());
        const Clock::time_point now = Clock::now();
        if (sctp_socket_ != nullptr) {
            tick_sctp();
        }
        receive(now);
        gather(now);
        check(now);
        if (dtls_started_ && !dtls_done_ && !failed()) {
            handshake();
        }
        if (dtls_done_) {
            read_dtls();
        }
        if (sctp_socket_ != nullptr) {
            read_sctp();
            flush();
        }
        watch(now);
        deliver();
    }

    void close() override {
        const std::lock_guard lock(sctp_mutex());
        shut();
        state_ = WebRtcPeerConnection::ConnectionState::Closed;
        signaling_ = WebRtcPeerConnection::SignalingState::Closed;
    }

    [[nodiscard]] WebRtcPeerConnection::ConnectionState connection_state() const override {
        return state_;
    }
    [[nodiscard]] WebRtcPeerConnection::GatheringState gathering_state() const override {
        return gathering_;
    }
    [[nodiscard]] WebRtcPeerConnection::SignalingState signaling_state() const override {
        return signaling_;
    }

    // DataChannelBackend.
    Result<void> send_message(WebRtcDataChannel::State& channel,
                              std::span<const std::uint8_t> message, bool text) override {
        const std::lock_guard lock(sctp_mutex());
        std::uint32_t ppid = text ? kPpidString : kPpidBinary;
        if (message.empty()) {
            ppid = text ? kPpidStringEmpty : kPpidBinaryEmpty;
        }
        Outgoing out;
        out.stream = static_cast<std::uint16_t>(channel.id);
        out.ppid = ppid;
        out.unordered = !channel.ordered;
        if (channel.max_retransmits >= 0) {
            out.policy = SCTP_PR_SCTP_RTX;
            out.value = static_cast<std::uint32_t>(channel.max_retransmits);
        } else if (channel.max_packet_life_time >= 0) {
            out.policy = SCTP_PR_SCTP_TTL;
            out.value = static_cast<std::uint32_t>(channel.max_packet_life_time);
        }
        out.bytes.assign(message.begin(), message.end());
        if (out.bytes.empty()) {
            out.bytes.push_back(0);
        }
        outgoing_.push_back(std::move(out));
        flush();
        return {};
    }

    void close_channel(WebRtcDataChannel::State& channel) override {
        const std::lock_guard lock(sctp_mutex());
        if (!sctp_up_ || channel.id < 0) {
            channel.ready = WebRtcDataChannel::ReadyState::Closed;
            return;
        }
        channel.ready = WebRtcDataChannel::ReadyState::Closing;
        reset_stream(static_cast<std::uint16_t>(channel.id));
    }

    [[nodiscard]] std::size_t
    buffered_amount(const WebRtcDataChannel::State& channel) const override {
        std::size_t bytes = 0;
        for (const Outgoing& out : outgoing_) {
            if (out.stream == channel.id && out.ppid != kPpidControl) {
                bytes += out.bytes.size();
            }
        }
        return bytes;
    }

    // usrsctp's packets for the other side, in DTLS.
    int send_sctp_packet(std::span<const std::uint8_t> packet) {
        if (!dtls_done_) {
            return -1;
        }
        const int written = mbedtls_ssl_write(&ssl_, packet.data(), packet.size());
        return written >= 0 ? 0 : -1;
    }

private:
    // What a connection starts with, so initialize() starts over.
    void reset_state() {
        local_candidates_.clear();
        remote_candidates_.clear();
        pairs_.clear();
        servers_.clear();
        channels_.clear();
        outgoing_.clear();
        dtls_in_.clear();
        pending_descriptions_.clear();
        pending_candidates_.clear();
        pending_channels_.clear();
        state_ = WebRtcPeerConnection::ConnectionState::New;
        gathering_ = WebRtcPeerConnection::GatheringState::New;
        signaling_ = WebRtcPeerConnection::SignalingState::Stable;
        remote_ufrag_.clear();
        remote_pwd_.clear();
        remote_fingerprint_.clear();
        remote_known_ = false;
        mid_ = "0";
        mid_known_ = false;
        remote_sctp_port_ = kSctpPort;
        controlling_ = false;
        dtls_client_ = false;
        dtls_role_known_ = false;
        selected_.reset();
        nominating_.reset();
        dtls_started_ = false;
        dtls_done_ = false;
        sctp_up_ = false;
        initialized_ = false;
    }

    enum class PairState : std::uint8_t { Waiting, InProgress, Succeeded, Failed };

    struct LocalCandidate {
        stun::Address address;
        std::uint32_t priority = 0;
        bool host = true;
    };
    struct RemoteCandidate {
        stun::Address address;
        std::uint32_t priority = 0;
    };
    struct Pair {
        std::size_t remote = 0;
        PairState state = PairState::Waiting;
        std::array<std::uint8_t, 12> transaction{};
        Clock::time_point sent_at;
        int attempts = 0;
        bool nominate = false;
        bool due = true;
    };
    struct Server {
        stun::Address address;
        std::array<std::uint8_t, 12> transaction{};
        Clock::time_point sent_at;
        int attempts = 0;
        bool done = false;
    };
    struct Outgoing {
        std::uint16_t stream = 0;
        std::uint32_t ppid = 0;
        bool unordered = false;
        std::uint16_t policy = SCTP_PR_SCTP_NONE;
        std::uint32_t value = 0;
        std::vector<std::uint8_t> bytes;
    };

    [[nodiscard]] bool failed() const {
        return state_ == WebRtcPeerConnection::ConnectionState::Failed;
    }

    Result<void> ensure_initialized() {
        if (initialized_) {
            return {};
        }
        return initialize({});
    }

    // --- random values and text ---

    std::uint64_t random64() {
        std::array<unsigned char, 8> bytes{};
        (void)mbedtls_ctr_drbg_random(&random_, bytes.data(), bytes.size());
        std::uint64_t value = 0;
        for (const unsigned char byte : bytes) {
            value = (value << 8U) | byte;
        }
        return value;
    }

    std::string random_text(std::size_t length) {
        static constexpr std::string_view kAlphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::vector<unsigned char> bytes(length);
        (void)mbedtls_ctr_drbg_random(&random_, bytes.data(), bytes.size());
        std::string text;
        for (const unsigned char byte : bytes) {
            text.push_back(kAlphabet.at(byte % kAlphabet.size()));
        }
        return text;
    }

    std::array<std::uint8_t, 12> random_transaction() {
        std::array<std::uint8_t, 12> id{};
        (void)mbedtls_ctr_drbg_random(&random_, id.data(), id.size());
        return id;
    }

    static std::string fingerprint_text(std::span<const unsigned char> digest) {
        static constexpr std::string_view kHex = "0123456789ABCDEF";
        std::string text;
        for (const unsigned char byte : digest) {
            if (!text.empty()) {
                text.push_back(':');
            }
            text.push_back(kHex.at(byte >> 4U));
            text.push_back(kHex.at(byte & 0xFU));
        }
        return text;
    }

    [[nodiscard]] std::string description(std::string_view setup) const {
        std::string sdp;
        sdp += "v=0\r\n";
        sdp += "o=- " + session_id_ + " 2 IN IP4 127.0.0.1\r\n";
        sdp += "s=-\r\n";
        sdp += "t=0 0\r\n";
        sdp += "a=group:BUNDLE " + mid_ + "\r\n";
        sdp += "a=msid-semantic: WMS\r\n";
        sdp += "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n";
        sdp += "c=IN IP4 0.0.0.0\r\n";
        sdp += "a=ice-ufrag:" + local_ufrag_ + "\r\n";
        sdp += "a=ice-pwd:" + local_pwd_ + "\r\n";
        sdp += "a=ice-options:trickle\r\n";
        sdp += "a=fingerprint:sha-256 " + fingerprint_ + "\r\n";
        sdp += "a=setup:" + std::string(setup) + "\r\n";
        sdp += "a=mid:" + mid_ + "\r\n";
        sdp += "a=sctp-port:" + std::to_string(kSctpPort) + "\r\n";
        sdp += "a=max-message-size:" + std::to_string(kMaxDataChannelMessage) + "\r\n";
        return sdp;
    }

    // --- candidates ---

    void add_stun_server(std::string_view url) {
        if (!starts_with(url, "stun:")) {
            return; // TURN servers and stuns: aren't supported natively
        }
        std::string_view rest = url.substr(5);
        std::uint16_t port = 3478;
        if (const std::size_t colon = rest.rfind(':'); colon != std::string_view::npos) {
            unsigned value = 0;
            const std::string_view text = rest.substr(colon + 1);
            std::from_chars(text.data(), text.data() + text.size(), value);
            if (value > 0 && value < 65536) {
                port = static_cast<std::uint16_t>(value);
            }
            rest = rest.substr(0, colon);
        }
        ENetAddress address{};
        const std::string host(rest);
        if (enet_address_set_host_ip(&address, host.c_str()) != 0 &&
            enet_address_set_host(&address, host.c_str()) != 0) {
            return;
        }
        address.port = port;
        Server server;
        server.address = from_enet(address);
        servers_.push_back(server);
    }

    // This machine's address on its default route (no packet is sent), and the loopback one.
    [[nodiscard]] std::vector<std::uint32_t> host_addresses() const {
        std::vector<std::uint32_t> hosts;
        const ENetSocket probe = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        if (probe != ENET_SOCKET_NULL) {
            ENetAddress target{};
            target.host = ENET_HOST_TO_NET_32(0xC0000201U); // 192.0.2.1, a documentation address
            target.port = 9;
            ENetAddress local{};
            if (enet_socket_connect(probe, &target) == 0 &&
                enet_socket_get_address(probe, &local) == 0) {
                const std::uint32_t host = ENET_NET_TO_HOST_32(local.host);
                if (host != 0 && (host >> 24U) != 127) {
                    hosts.push_back(host);
                }
            }
            enet_socket_destroy(probe);
        }
        hosts.push_back(0x7F000001U);
        return hosts;
    }

    void start_gathering() {
        if (gathering_ != WebRtcPeerConnection::GatheringState::New) {
            return;
        }
        gathering_ = WebRtcPeerConnection::GatheringState::Gathering;
        std::uint32_t preference = 65535;
        for (const std::uint32_t host : host_addresses()) {
            LocalCandidate candidate;
            candidate.address = stun::Address{host, local_port_};
            candidate.priority = candidate_priority(kTypeHost, preference--);
            local_candidates_.push_back(candidate);
            announce(candidate, local_candidates_.size());
        }
    }

    void announce(const LocalCandidate& candidate, std::size_t foundation) {
        std::string line =
            "candidate:" + std::to_string(foundation) + " 1 udp " +
            std::to_string(candidate.priority) + " " + address_text(candidate.address.host) + " " +
            std::to_string(candidate.address.port) + " typ " + (candidate.host ? "host" : "srflx");
        if (!candidate.host) {
            line += " raddr 0.0.0.0 rport 0";
        }
        line += " generation 0";
        pending_candidates_.push_back(std::move(line));
    }

    // Takes a candidate line; false for one this side can't use.
    bool add_remote_candidate(std::string_view line) {
        if (starts_with(line, "a=")) {
            line.remove_prefix(2);
        }
        const auto parts = split(line, ' ');
        if (parts.size() < 8 || !starts_with(parts[0], "candidate:") || parts[1] != "1" ||
            !same_text(parts[2], "udp") || parts[6] != "typ") {
            return false;
        }
        unsigned long priority = 0;
        unsigned port = 0;
        std::from_chars(parts[3].data(), parts[3].data() + parts[3].size(), priority);
        std::from_chars(parts[5].data(), parts[5].data() + parts[5].size(), port);
        const auto host = parse_ipv4(parts[4]);
        if (!host || port == 0 || port > 65535) {
            return false; // IPv6 and hidden (.local) addresses
        }
        remote_candidate(stun::Address{*host, static_cast<std::uint16_t>(port)},
                         static_cast<std::uint32_t>(priority));
        return true;
    }

    std::size_t remote_candidate(const stun::Address& address, std::uint32_t priority) {
        for (std::size_t i = 0; i < remote_candidates_.size(); ++i) {
            if (remote_candidates_[i].address == address) {
                return i;
            }
        }
        remote_candidates_.push_back(RemoteCandidate{address, priority});
        Pair pair;
        pair.remote = remote_candidates_.size() - 1;
        pairs_.push_back(pair);
        return remote_candidates_.size() - 1;
    }

    Pair* pair_for(const stun::Address& address) {
        for (Pair& pair : pairs_) {
            if (remote_candidates_[pair.remote].address == address) {
                return &pair;
            }
        }
        return nullptr;
    }

    // --- the socket ---

    void send_to(const stun::Address& address, std::span<const std::uint8_t> bytes) {
        if (socket_ == ENET_SOCKET_NULL) {
            return;
        }
        const ENetAddress to = to_enet(address);
        ENetBuffer buffer{};
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        buffer.data = const_cast<std::uint8_t*>(bytes.data());
        buffer.dataLength = bytes.size();
        (void)enet_socket_send(socket_, &to, &buffer, 1);
    }

    void receive(Clock::time_point now) {
        if (socket_ == ENET_SOCKET_NULL) {
            return;
        }
        datagram_.resize(kDatagram);
        while (true) {
            ENetAddress from{};
            ENetBuffer buffer{};
            buffer.data = datagram_.data();
            buffer.dataLength = datagram_.size();
            const int got = enet_socket_receive(socket_, &from, &buffer, 1);
            if (got <= 0) {
                return;
            }
            const std::span<const std::uint8_t> packet(datagram_.data(),
                                                       static_cast<std::size_t>(got));
            const stun::Address source = from_enet(from);
            if (stun::is_stun(packet)) {
                on_stun(source, packet, now);
            } else if (packet[0] >= 20 && packet[0] <= 63) {
                // DTLS, from an address checks know.
                if (pair_for(source) != nullptr) {
                    if (selected_ &&
                        remote_candidates_[pairs_[*selected_].remote].address == source) {
                        last_received_ = now;
                    }
                    dtls_in_.emplace_back(packet.begin(), packet.end());
                }
            }
        }
    }

    // --- ICE ---

    [[nodiscard]] std::uint32_t local_priority() const {
        return candidate_priority(kTypePeerReflexive, 65535);
    }

    void on_stun(const stun::Address& source, std::span<const std::uint8_t> packet,
                 Clock::time_point now) {
        const auto message = stun::decode(packet);
        if (!message) {
            return;
        }
        if (message->type == stun::kBindingRequest) {
            on_check(source, packet, *message, now);
        } else if (message->type == stun::kBindingSuccess || message->type == stun::kBindingError) {
            on_response(source, packet, *message, now);
        }
    }

    void on_check(const stun::Address& source, std::span<const std::uint8_t> packet,
                  const stun::Message& request, Clock::time_point now) {
        if (!request.username || !starts_with(*request.username, local_ufrag_ + ":") ||
            !stun::check_integrity(packet, local_pwd_)) {
            return;
        }
        // Role conflicts (RFC 8445 7.3.1.1): the larger tie-breaker controls.
        if (controlling_ && request.ice_controlling) {
            if (tiebreaker_ >= *request.ice_controlling) {
                respond_error(source, request, 487);
                return;
            }
            controlling_ = false;
        } else if (!controlling_ && request.ice_controlled) {
            if (tiebreaker_ >= *request.ice_controlled) {
                controlling_ = true;
            } else {
                respond_error(source, request, 487);
                return;
            }
        }
        stun::Message response;
        response.type = stun::kBindingSuccess;
        response.transaction = request.transaction;
        response.mapped = source;
        send_to(source, stun::encode(response, local_pwd_));

        const std::size_t remote =
            remote_candidate(source, request.priority.value_or(local_priority()));
        Pair* pair = pair_for(remote_candidates_[remote].address);
        if (pair != nullptr && pair->state != PairState::Succeeded) {
            pair->due = true; // a triggered check
            if (pair->state == PairState::Failed) {
                pair->state = PairState::Waiting;
                pair->attempts = 0;
            }
        }
        if (selected_ && remote_candidates_[pairs_[*selected_].remote].address == source) {
            last_received_ = now;
        }
        if (request.use_candidate && !controlling_ && !selected_ && pair != nullptr) {
            select(static_cast<std::size_t>(pair - pairs_.data()), now);
        }
    }

    void respond_error(const stun::Address& source, const stun::Message& request, int code) {
        stun::Message response;
        response.type = stun::kBindingError;
        response.transaction = request.transaction;
        response.error_code = code;
        send_to(source, stun::encode(response, local_pwd_));
    }

    void on_response(const stun::Address& source, std::span<const std::uint8_t> packet,
                     const stun::Message& response, Clock::time_point now) {
        for (Server& server : servers_) {
            if (!server.done && server.transaction == response.transaction) {
                server.done = true;
                if (response.type == stun::kBindingSuccess && response.mapped) {
                    add_reflexive(*response.mapped);
                }
                return;
            }
        }
        for (std::size_t i = 0; i < pairs_.size(); ++i) {
            Pair& pair = pairs_[i];
            if (pair.transaction != response.transaction || pair.attempts == 0) {
                continue;
            }
            if (remote_candidates_[pair.remote].address != source ||
                !stun::check_integrity(packet, remote_pwd_)) {
                return;
            }
            if (response.type == stun::kBindingError) {
                if (response.error_code == 487) {
                    controlling_ = !controlling_;
                    pair.due = true;
                } else {
                    pair.state = PairState::Failed;
                }
                return;
            }
            pair.state = PairState::Succeeded;
            if (selected_ && *selected_ == i) {
                last_received_ = now;
            }
            if (pair.nominate && controlling_ && !selected_) {
                select(i, now);
            }
            return;
        }
    }

    void add_reflexive(const stun::Address& mapped) {
        for (const LocalCandidate& candidate : local_candidates_) {
            if (candidate.address == mapped) {
                return;
            }
        }
        LocalCandidate candidate;
        candidate.address = mapped;
        candidate.host = false;
        candidate.priority = candidate_priority(kTypeServerReflexive, 65535);
        local_candidates_.push_back(candidate);
        announce(candidate, local_candidates_.size());
    }

    void gather(Clock::time_point now) {
        if (gathering_ != WebRtcPeerConnection::GatheringState::Gathering) {
            return;
        }
        bool done = true;
        for (Server& server : servers_) {
            if (server.done) {
                continue;
            }
            if (server.attempts >= kServerAttempts && now - server.sent_at >= kServerInterval) {
                server.done = true;
                continue;
            }
            done = false;
            if (server.attempts == 0 || now - server.sent_at >= kServerInterval) {
                stun::Message request;
                request.transaction =
                    server.attempts == 0 ? random_transaction() : server.transaction;
                server.transaction = request.transaction;
                send_to(server.address, stun::encode(request));
                server.sent_at = now;
                ++server.attempts;
            }
        }
        if (done) {
            gathering_ = WebRtcPeerConnection::GatheringState::Complete;
        }
    }

    void send_check(Pair& pair, bool nominate, Clock::time_point now) {
        stun::Message request;
        request.transaction = random_transaction();
        request.username = remote_ufrag_ + ":" + local_ufrag_;
        request.priority = local_priority();
        if (controlling_) {
            request.ice_controlling = tiebreaker_;
            request.use_candidate = nominate;
        } else {
            request.ice_controlled = tiebreaker_;
        }
        send_to(remote_candidates_[pair.remote].address, stun::encode(request, remote_pwd_));
        pair.transaction = request.transaction;
        pair.sent_at = now;
        pair.nominate = nominate;
        pair.due = false;
        ++pair.attempts;
    }

    // The pair checks go first on: the highest priority, as RFC 8445 6.1.2.3 orders them.
    [[nodiscard]] std::uint64_t pair_priority(const Pair& pair) const {
        const std::uint64_t local = candidate_priority(kTypeHost, 65535);
        const std::uint64_t remote = remote_candidates_[pair.remote].priority;
        const std::uint64_t g = controlling_ ? local : remote;
        const std::uint64_t d = controlling_ ? remote : local;
        return (std::min(g, d) << 32U) + (2 * std::max(g, d)) + (g > d ? 1 : 0);
    }

    void check(Clock::time_point now) {
        if (!remote_known_ || failed() || local_candidates_.empty()) {
            return;
        }
        if (selected_) {
            // Consent: keep the pair open and hear that the other side is there.
            Pair& pair = pairs_[*selected_];
            if (now - pair.sent_at >= kConsentInterval) {
                send_check(pair, false, now);
            }
            return;
        }
        for (Pair& pair : pairs_) {
            if (pair.state == PairState::Succeeded || pair.state == PairState::Failed) {
                continue;
            }
            if (pair.attempts >= kCheckAttempts && now - pair.sent_at >= kCheckInterval) {
                pair.state = PairState::Failed;
                continue;
            }
            if (pair.due || now - pair.sent_at >= kCheckInterval) {
                send_check(pair, false, now);
                pair.state = PairState::InProgress;
            }
        }
        if (controlling_) {
            // Nominates the best pair that works (regular nomination, RFC 8445 8.1.1).
            std::optional<std::size_t> best;
            for (std::size_t i = 0; i < pairs_.size(); ++i) {
                if (pairs_[i].state == PairState::Succeeded &&
                    (!best || pair_priority(pairs_[i]) > pair_priority(pairs_[*best]))) {
                    best = i;
                }
            }
            if (best && (!nominating_ || *nominating_ != *best ||
                         now - pairs_[*best].sent_at >= kCheckInterval)) {
                nominating_ = best;
                send_check(pairs_[*best], true, now);
            }
        }
        if (now - remote_set_at_ > kConnectTimeout) {
            state_ = WebRtcPeerConnection::ConnectionState::Failed;
            close_channels();
        }
    }

    void select(std::size_t pair, Clock::time_point now) {
        selected_ = pair;
        last_received_ = now;
        start_dtls();
    }

    // Drops a connection the other side stopped answering.
    void watch(Clock::time_point now) {
        if (!selected_ || failed()) {
            return;
        }
        if (now - last_received_ > kFailAfter) {
            state_ = WebRtcPeerConnection::ConnectionState::Failed;
            close_channels();
        } else if (now - last_received_ > kDisconnectAfter) {
            state_ = WebRtcPeerConnection::ConnectionState::Disconnected;
        } else if (state_ == WebRtcPeerConnection::ConnectionState::Disconnected && dtls_done_ &&
                   sctp_up_) {
            state_ = WebRtcPeerConnection::ConnectionState::Connected;
        }
    }

    // --- DTLS ---

    static int dtls_send(void* context, const unsigned char* bytes, std::size_t size) {
        auto* self = static_cast<NativeConnection*>(context);
        if (!self->selected_) {
            return MBEDTLS_ERR_SSL_WANT_WRITE;
        }
        self->send_to(self->remote_candidates_[self->pairs_[*self->selected_].remote].address,
                      std::span<const std::uint8_t>(bytes, size));
        return static_cast<int>(size);
    }

    static int dtls_receive(void* context, unsigned char* bytes, std::size_t size) {
        auto* self = static_cast<NativeConnection*>(context);
        if (self->dtls_in_.empty()) {
            return MBEDTLS_ERR_SSL_WANT_READ;
        }
        const std::vector<std::uint8_t> datagram = std::move(self->dtls_in_.front());
        self->dtls_in_.pop_front();
        const std::size_t taken = std::min(size, datagram.size());
        std::copy_n(datagram.begin(), taken, bytes);
        return static_cast<int>(taken);
    }

    static void dtls_set_timer(void* context, std::uint32_t intermediate, std::uint32_t final) {
        auto* self = static_cast<NativeConnection*>(context);
        if (final == 0) {
            self->timer_set_ = false;
            return;
        }
        self->timer_set_ = true;
        self->timer_intermediate_ = Clock::now() + milliseconds(intermediate);
        self->timer_final_ = Clock::now() + milliseconds(final);
    }

    static int dtls_get_timer(void* context) {
        const auto* self = static_cast<const NativeConnection*>(context);
        if (!self->timer_set_) {
            return -1;
        }
        const Clock::time_point now = Clock::now();
        if (now >= self->timer_final_) {
            return 2;
        }
        return now >= self->timer_intermediate_ ? 1 : 0;
    }

    void start_dtls() {
        if (dtls_started_) {
            return;
        }
        dtls_started_ = true;
        const int endpoint = dtls_client_ ? MBEDTLS_SSL_IS_CLIENT : MBEDTLS_SSL_IS_SERVER;
        if (mbedtls_ssl_config_defaults(&dtls_config_, endpoint, MBEDTLS_SSL_TRANSPORT_DATAGRAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
            fail();
            return;
        }
        mbedtls_ssl_conf_min_tls_version(&dtls_config_, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&dtls_config_, MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_rng(&dtls_config_, mbedtls_ctr_drbg_random, &random_);
        // Each side's certificate is its own, checked against the description's fingerprint
        // once the handshake ends.
        mbedtls_ssl_conf_authmode(&dtls_config_, MBEDTLS_SSL_VERIFY_OPTIONAL);
        mbedtls_ssl_conf_handshake_timeout(&dtls_config_, 400, 30000);
        if (!dtls_client_) {
            // ICE checked the other side already: no cookie exchange.
            mbedtls_ssl_conf_dtls_cookies(&dtls_config_, nullptr, nullptr, nullptr);
        }
        if (mbedtls_ssl_conf_own_cert(&dtls_config_, &certificate_, &key_) != 0 ||
            mbedtls_ssl_setup(&ssl_, &dtls_config_) != 0) {
            fail();
            return;
        }
        mbedtls_ssl_set_mtu(&ssl_, kDtlsMtu);
        mbedtls_ssl_set_bio(&ssl_, this, &dtls_send, &dtls_receive, nullptr);
        mbedtls_ssl_set_timer_cb(&ssl_, this, &dtls_set_timer, &dtls_get_timer);
        handshake();
    }

    void handshake() {
        const int result = mbedtls_ssl_handshake(&ssl_);
        if (result == MBEDTLS_ERR_SSL_WANT_READ || result == MBEDTLS_ERR_SSL_WANT_WRITE ||
            result == MBEDTLS_ERR_SSL_TIMEOUT) {
            return;
        }
        if (result != 0) {
            fail();
            return;
        }
        // The other side's certificate must be the one its description named.
        const mbedtls_x509_crt* peer = mbedtls_ssl_get_peer_cert(&ssl_);
        if (peer == nullptr) {
            fail();
            return;
        }
        std::array<unsigned char, 32> digest{};
        (void)mbedtls_sha256(peer->raw.p, peer->raw.len, digest.data(), 0);
        if (!same_text(fingerprint_text(digest), remote_fingerprint_)) {
            fail();
            return;
        }
        dtls_done_ = true;
        state_ = WebRtcPeerConnection::ConnectionState::Connected;
        start_sctp_association();
    }

    void read_dtls() {
        std::array<unsigned char, 2048> record{};
        while (true) {
            const int got = mbedtls_ssl_read(&ssl_, record.data(), record.size());
            if (got > 0) {
                if (sctp_socket_ != nullptr) {
                    usrsctp_conninput(this, record.data(), static_cast<std::size_t>(got), 0);
                }
                continue;
            }
            if (got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                lose();
            }
            return;
        }
    }

    void fail() {
        state_ = WebRtcPeerConnection::ConnectionState::Failed;
        close_channels();
    }

    void lose() {
        state_ = WebRtcPeerConnection::ConnectionState::Disconnected;
        sctp_up_ = false;
        close_channels();
    }

    // --- SCTP ---

    void start_sctp_association() {
        start_sctp();
        usrsctp_register_address(this);
        sctp_connections().insert(this);
        sctp_socket_ =
            usrsctp_socket(AF_CONN, SOCK_STREAM, IPPROTO_SCTP, nullptr, nullptr, 0, nullptr);
        if (sctp_socket_ == nullptr) {
            fail();
            return;
        }
        usrsctp_set_non_blocking(sctp_socket_, 1);
        struct linger off {};
        off.l_onoff = 1;
        off.l_linger = 0;
        usrsctp_setsockopt(sctp_socket_, SOL_SOCKET, SO_LINGER, &off, sizeof(off));
        sctp_assoc_value reset{};
        reset.assoc_id = SCTP_ALL_ASSOC;
        reset.assoc_value = SCTP_ENABLE_RESET_STREAM_REQ;
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_ENABLE_STREAM_RESET, &reset,
                           sizeof(reset));
        const int on = 1;
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_RECVRCVINFO, &on, sizeof(on));
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_NODELAY, &on, sizeof(on));
        for (const std::uint16_t type :
             {std::uint16_t{SCTP_ASSOC_CHANGE}, std::uint16_t{SCTP_STREAM_RESET_EVENT}}) {
            sctp_event event{};
            event.se_assoc_id = SCTP_ALL_ASSOC;
            event.se_type = type;
            event.se_on = 1;
            usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_EVENT, &event, sizeof(event));
        }
        sctp_initmsg init{};
        init.sinit_num_ostreams = kSctpStreams;
        init.sinit_max_instreams = kSctpStreams;
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_INITMSG, &init, sizeof(init));
        sctp_paddrparams path{};
        path.spp_assoc_id = SCTP_FUTURE_ASSOC;
        path.spp_flags = SPP_PMTUD_DISABLE;
        path.spp_pathmtu = kSctpMtu;
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_PEER_ADDR_PARAMS, &path, sizeof(path));

        sockaddr_conn local = conn_address(kSctpPort);
        sockaddr_conn remote = conn_address(remote_sctp_port_);
        // NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
        if (usrsctp_bind(sctp_socket_, reinterpret_cast<sockaddr*>(&local), sizeof(local)) != 0) {
            fail();
            return;
        }
        // Both sides connect, and SCTP joins the two attempts into one association.
        const int connected =
            usrsctp_connect(sctp_socket_, reinterpret_cast<sockaddr*>(&remote), sizeof(remote));
        // NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
        if (connected != 0 && errno != EINPROGRESS) {
            fail();
        }
    }

    sockaddr_conn conn_address(std::uint16_t port) {
        sockaddr_conn address{};
#if defined(__APPLE__) || defined(__Bitrig__) || defined(__DragonFly__) || defined(__FreeBSD__) || \
    defined(__OpenBSD__) || defined(__NetBSD__)
        address.sconn_len = sizeof(address);
#endif
        address.sconn_family = AF_CONN;
        address.sconn_port = static_cast<std::uint16_t>((port >> 8U) | (port << 8U));
        address.sconn_addr = this;
        return address;
    }

    void read_sctp() {
        sctp_buffer_.resize(kMaxDataChannelMessage + 4096);
        while (sctp_socket_ != nullptr) {
            sctp_rcvinfo info{};
            auto info_size = static_cast<socklen_t>(sizeof(info));
            unsigned int info_type = 0;
            int flags = 0;
            sockaddr_conn from{};
            auto from_size = static_cast<socklen_t>(sizeof(from));
            const auto got =
                usrsctp_recvv(sctp_socket_, sctp_buffer_.data(), sctp_buffer_.size(),
                              reinterpret_cast<sockaddr*>(
                                  &from), // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
                              &from_size, &info, &info_size, &info_type, &flags);
            if (got <= 0) {
                return;
            }
            sctp_message_.insert(sctp_message_.end(), sctp_buffer_.begin(),
                                 sctp_buffer_.begin() + got);
            if ((flags & MSG_EOR) == 0) {
                continue;
            }
            std::vector<std::uint8_t> message = std::move(sctp_message_);
            sctp_message_.clear();
            if ((flags & MSG_NOTIFICATION) != 0) {
                on_notification(message);
            } else if (info_type == SCTP_RECVV_RCVINFO) {
                on_message(info.rcv_sid, network32(info.rcv_ppid), std::move(message));
            }
        }
    }

    void on_notification(const std::vector<std::uint8_t>& bytes) {
        std::uint16_t type = 0;
        if (bytes.size() < sizeof(type)) {
            return;
        }
        std::memcpy(&type, bytes.data(), sizeof(type));
        if (type == SCTP_ASSOC_CHANGE && bytes.size() >= sizeof(sctp_assoc_change)) {
            // Read field by field: the struct ends in a flexible array, which MSVC can't hold
            // in a local.
            decltype(sctp_assoc_change::sac_state) state = 0;
            std::memcpy(&state, bytes.data() + offsetof(sctp_assoc_change, sac_state),
                        sizeof(state));
            if (state == SCTP_COMM_UP) {
                sctp_up_ = true;
                assign_ids();
                for (const auto& channel : channels_) {
                    open_channel(*channel);
                }
            } else if (state == SCTP_COMM_LOST || state == SCTP_SHUTDOWN_COMP ||
                       state == SCTP_CANT_STR_ASSOC) {
                lose();
            }
        } else if (type == SCTP_STREAM_RESET_EVENT) {
            const std::size_t list = offsetof(sctp_stream_reset_event, strreset_stream_list);
            if (bytes.size() < list) {
                return;
            }
            std::uint16_t flags = 0;
            std::memcpy(&flags, bytes.data() + offsetof(sctp_stream_reset_event, strreset_flags),
                        sizeof(flags));
            if ((flags & SCTP_STREAM_RESET_INCOMING_SSN) == 0) {
                return;
            }
            for (std::size_t at = list; at + 2 <= bytes.size(); at += 2) {
                std::uint16_t stream = 0;
                std::memcpy(&stream, bytes.data() + at, sizeof(stream));
                on_stream_reset(stream);
            }
        }
    }

    // The other side closed a stream: its channel closes, and this side's half with it.
    void on_stream_reset(std::uint16_t stream) {
        for (auto it = channels_.begin(); it != channels_.end(); ++it) {
            WebRtcDataChannel::State& channel = **it;
            if (channel.id != stream) {
                continue;
            }
            if (channel.ready != WebRtcDataChannel::ReadyState::Closing) {
                reset_stream(stream);
            }
            channel.ready = WebRtcDataChannel::ReadyState::Closed;
            channel.backend = nullptr;
            channels_.erase(it);
            return;
        }
    }

    void reset_stream(std::uint16_t stream) {
        if (sctp_socket_ == nullptr) {
            return;
        }
        // Written field by field: the struct ends in a flexible array (the streams), which MSVC
        // can't hold in a local.
        const std::size_t list = offsetof(sctp_reset_streams, srs_stream_list);
        std::vector<std::uint8_t> request(list + sizeof(stream));
        const decltype(sctp_reset_streams::srs_assoc_id) assoc = SCTP_ALL_ASSOC;
        const decltype(sctp_reset_streams::srs_flags) flags = SCTP_STREAM_RESET_OUTGOING;
        const decltype(sctp_reset_streams::srs_number_streams) count = 1;
        std::memcpy(request.data() + offsetof(sctp_reset_streams, srs_assoc_id), &assoc,
                    sizeof(assoc));
        std::memcpy(request.data() + offsetof(sctp_reset_streams, srs_flags), &flags,
                    sizeof(flags));
        std::memcpy(request.data() + offsetof(sctp_reset_streams, srs_number_streams), &count,
                    sizeof(count));
        std::memcpy(request.data() + list, &stream, sizeof(stream));
        usrsctp_setsockopt(sctp_socket_, IPPROTO_SCTP, SCTP_RESET_STREAMS, request.data(),
                           static_cast<socklen_t>(request.size()));
    }

    void on_message(std::uint16_t stream, std::uint32_t ppid, std::vector<std::uint8_t> bytes) {
        if (ppid == kPpidControl) {
            on_control(stream, bytes);
            return;
        }
        WebRtcDataChannel::State* channel = channel_on(stream);
        if (channel == nullptr || channel->ready == WebRtcDataChannel::ReadyState::Closed) {
            return;
        }
        if (channel->ready == WebRtcDataChannel::ReadyState::Connecting) {
            channel->ready = WebRtcDataChannel::ReadyState::Open; // data acknowledges an open
        }
        switch (ppid) {
        case kPpidString:
        case kPpidStringPartial:
            channel->receive(std::move(bytes), true);
            break;
        case kPpidBinary:
        case kPpidBinaryPartial:
            channel->receive(std::move(bytes), false);
            break;
        case kPpidStringEmpty:
            channel->receive({}, true);
            break;
        case kPpidBinaryEmpty:
            channel->receive({}, false);
            break;
        default:
            break;
        }
    }

    // DATA_CHANNEL_OPEN and DATA_CHANNEL_ACK (RFC 8832).
    void on_control(std::uint16_t stream, const std::vector<std::uint8_t>& bytes) {
        if (bytes.empty()) {
            return;
        }
        if (bytes[0] == kDcepAck) {
            if (WebRtcDataChannel::State* channel = channel_on(stream);
                channel != nullptr && channel->ready == WebRtcDataChannel::ReadyState::Connecting) {
                channel->ready = WebRtcDataChannel::ReadyState::Open;
            }
            return;
        }
        if (bytes[0] != kDcepOpen || bytes.size() < 12 || channel_on(stream) != nullptr) {
            return;
        }
        const std::uint8_t type = bytes[1];
        const std::uint32_t parameter = (std::uint32_t{bytes[4]} << 24U) |
                                        (std::uint32_t{bytes[5]} << 16U) |
                                        (std::uint32_t{bytes[6]} << 8U) | bytes[7];
        const std::size_t label_size = (std::size_t{bytes[8]} << 8U) | bytes[9];
        const std::size_t protocol_size = (std::size_t{bytes[10]} << 8U) | bytes[11];
        if (12 + label_size + protocol_size > bytes.size()) {
            return;
        }
        auto channel = std::make_shared<WebRtcDataChannel::State>();
        channel->id = stream;
        channel->label.assign(bytes.begin() + 12,
                              bytes.begin() + 12 + static_cast<std::ptrdiff_t>(label_size));
        channel->protocol.assign(bytes.begin() + 12 + static_cast<std::ptrdiff_t>(label_size),
                                 bytes.begin() + 12 +
                                     static_cast<std::ptrdiff_t>(label_size + protocol_size));
        channel->ordered = (type & 0x80U) == 0;
        if ((type & 0x7FU) == 0x01) {
            channel->max_retransmits = static_cast<int>(parameter);
        } else if ((type & 0x7FU) == 0x02) {
            channel->max_packet_life_time = static_cast<int>(parameter);
        }
        channel->ready = WebRtcDataChannel::ReadyState::Open;
        channel->backend = this;
        channels_.push_back(channel);
        Outgoing ack;
        ack.stream = stream;
        ack.ppid = kPpidControl;
        ack.bytes = {kDcepAck};
        outgoing_.push_back(std::move(ack));
        pending_channels_.push_back(std::make_shared<WebRtcDataChannel>(channel));
    }

    WebRtcDataChannel::State* channel_on(int stream) {
        for (const auto& channel : channels_) {
            if (channel->id == stream) {
                return channel.get();
            }
        }
        return nullptr;
    }

    // Streams for the channels this side announces: even for the DTLS client, odd for the
    // server (RFC 8832 6).
    void assign_ids() {
        int next = dtls_client_ ? 0 : 1;
        for (const auto& channel : channels_) {
            if (channel->id >= 0) {
                continue;
            }
            while (channel_on(next) != nullptr) {
                next += 2;
            }
            channel->id = next;
            next += 2;
        }
    }

    void open_channel(WebRtcDataChannel::State& channel) {
        if (channel.ready != WebRtcDataChannel::ReadyState::Connecting || channel.id < 0) {
            return;
        }
        if (channel.negotiated) {
            channel.ready = WebRtcDataChannel::ReadyState::Open;
            return;
        }
        std::uint8_t type = channel.ordered ? 0x00 : 0x80;
        std::uint32_t parameter = 0;
        if (channel.max_retransmits >= 0) {
            type |= 0x01U;
            parameter = static_cast<std::uint32_t>(channel.max_retransmits);
        } else if (channel.max_packet_life_time >= 0) {
            type |= 0x02U;
            parameter = static_cast<std::uint32_t>(channel.max_packet_life_time);
        }
        Outgoing open;
        open.stream = static_cast<std::uint16_t>(channel.id);
        open.ppid = kPpidControl;
        open.bytes = {kDcepOpen,
                      type,
                      0,
                      0,
                      static_cast<std::uint8_t>(parameter >> 24U),
                      static_cast<std::uint8_t>(parameter >> 16U),
                      static_cast<std::uint8_t>(parameter >> 8U),
                      static_cast<std::uint8_t>(parameter),
                      static_cast<std::uint8_t>(channel.label.size() >> 8U),
                      static_cast<std::uint8_t>(channel.label.size()),
                      static_cast<std::uint8_t>(channel.protocol.size() >> 8U),
                      static_cast<std::uint8_t>(channel.protocol.size())};
        open.bytes.insert(open.bytes.end(), channel.label.begin(), channel.label.end());
        open.bytes.insert(open.bytes.end(), channel.protocol.begin(), channel.protocol.end());
        outgoing_.push_back(std::move(open));
        flush();
    }

    // Sends what waits, in order, as far as SCTP's buffer takes it.
    void flush() {
        while (sctp_socket_ != nullptr && sctp_up_ && !outgoing_.empty()) {
            const Outgoing& out = outgoing_.front();
            sctp_sendv_spa spa{};
            spa.sendv_flags = SCTP_SEND_SNDINFO_VALID;
            spa.sendv_sndinfo.snd_sid = out.stream;
            spa.sendv_sndinfo.snd_flags =
                static_cast<std::uint16_t>(SCTP_EOR | (out.unordered ? SCTP_UNORDERED : 0));
            spa.sendv_sndinfo.snd_ppid = network32(out.ppid);
            if (out.policy != SCTP_PR_SCTP_NONE) {
                spa.sendv_flags |= SCTP_SEND_PRINFO_VALID;
                spa.sendv_prinfo.pr_policy = out.policy;
                spa.sendv_prinfo.pr_value = out.value;
            }
            const auto sent = usrsctp_sendv(sctp_socket_, out.bytes.data(), out.bytes.size(),
                                            nullptr, 0, &spa, sizeof(spa), SCTP_SENDV_SPA, 0);
            if (sent < 0) {
                if (errno == EWOULDBLOCK || errno == EAGAIN) {
                    return;
                }
                // A stream that was reset or a message SCTP refuses: drop it.
            }
            outgoing_.pop_front();
        }
    }

    void close_channels() {
        for (const auto& channel : channels_) {
            channel->ready = WebRtcDataChannel::ReadyState::Closed;
            channel->backend = nullptr;
        }
        channels_.clear();
        outgoing_.clear();
    }

    // Calls the callbacks with what waits.
    void deliver() {
        while (!pending_descriptions_.empty()) {
            const auto [type, sdp] = std::move(pending_descriptions_.front());
            pending_descriptions_.pop_front();
            if (on_session_description) {
                on_session_description(type, sdp);
            }
        }
        while (!pending_candidates_.empty()) {
            const std::string line = std::move(pending_candidates_.front());
            pending_candidates_.pop_front();
            if (on_ice_candidate) {
                on_ice_candidate(mid_, 0, line);
            }
        }
        while (!pending_channels_.empty()) {
            auto channel = std::move(pending_channels_.front());
            pending_channels_.pop_front();
            if (on_data_channel) {
                on_data_channel(std::move(channel));
            }
        }
    }

    // Lets go of the sockets and the association.
    void shut() {
        const std::lock_guard lock(sctp_mutex());
        close_channels();
        if (sctp_socket_ != nullptr) {
            usrsctp_close(sctp_socket_);
            sctp_socket_ = nullptr;
        }
        if (sctp_connections().erase(this) > 0) {
            usrsctp_deregister_address(this);
        }
        if (dtls_done_) {
            (void)mbedtls_ssl_close_notify(&ssl_);
        }
        if (dtls_started_) {
            mbedtls_ssl_free(&ssl_);
            mbedtls_ssl_init(&ssl_);
            mbedtls_ssl_config_free(&dtls_config_);
            mbedtls_ssl_config_init(&dtls_config_);
        }
        dtls_started_ = false;
        dtls_done_ = false;
        sctp_up_ = false;
        if (socket_ != ENET_SOCKET_NULL) {
            enet_socket_destroy(socket_);
            socket_ = ENET_SOCKET_NULL;
        }
    }

    mbedtls_entropy_context entropy_{};
    mbedtls_ctr_drbg_context random_{};
    mbedtls_x509_crt certificate_{};
    mbedtls_pk_context key_{};
    mbedtls_ssl_context ssl_{};
    mbedtls_ssl_config dtls_config_{};
    std::string fingerprint_;

    bool initialized_ = false;
    ENetSocket socket_ = ENET_SOCKET_NULL;
    std::uint16_t local_port_ = 0;
    std::vector<std::uint8_t> datagram_;
    std::string local_ufrag_;
    std::string local_pwd_;
    std::string session_id_;
    std::uint64_t tiebreaker_ = 0;
    std::string remote_ufrag_;
    std::string remote_pwd_;
    std::string remote_fingerprint_;
    bool remote_known_ = false;
    Clock::time_point remote_set_at_;
    std::string mid_ = "0";
    bool mid_known_ = false;
    std::uint16_t remote_sctp_port_ = kSctpPort;
    bool controlling_ = false;
    bool dtls_client_ = false;
    bool dtls_role_known_ = false;

    WebRtcPeerConnection::ConnectionState state_ = WebRtcPeerConnection::ConnectionState::New;
    WebRtcPeerConnection::GatheringState gathering_ = WebRtcPeerConnection::GatheringState::New;
    WebRtcPeerConnection::SignalingState signaling_ = WebRtcPeerConnection::SignalingState::Stable;

    std::vector<LocalCandidate> local_candidates_;
    std::vector<RemoteCandidate> remote_candidates_;
    std::vector<Pair> pairs_;
    std::vector<Server> servers_;
    std::optional<std::size_t> selected_;
    std::optional<std::size_t> nominating_;
    Clock::time_point last_received_;

    bool dtls_started_ = false;
    bool dtls_done_ = false;
    std::deque<std::vector<std::uint8_t>> dtls_in_;
    bool timer_set_ = false;
    Clock::time_point timer_intermediate_;
    Clock::time_point timer_final_;

    struct socket* sctp_socket_ = nullptr;
    bool sctp_up_ = false;
    std::vector<std::uint8_t> sctp_buffer_;
    std::vector<std::uint8_t> sctp_message_;
    std::vector<std::shared_ptr<WebRtcDataChannel::State>> channels_;
    std::deque<Outgoing> outgoing_;

    std::deque<std::pair<std::string, std::string>> pending_descriptions_;
    std::deque<std::string> pending_candidates_;
    std::deque<std::shared_ptr<WebRtcDataChannel>> pending_channels_;
};

int sctp_output(void* address, void* buffer, std::size_t length, std::uint8_t /*tos*/,
                std::uint8_t /*set_df*/) {
    const std::lock_guard lock(sctp_mutex());
    auto* connection = static_cast<NativeConnection*>(address);
    if (!sctp_connections().contains(connection)) {
        return -1;
    }
    return connection->send_sctp_packet(
        std::span<const std::uint8_t>(static_cast<const std::uint8_t*>(buffer), length));
}

} // namespace

bool webrtc_supported() {
    return true;
}

std::unique_ptr<WebRtcPeerConnection::Impl> make_webrtc_backend() {
    return std::make_unique<NativeConnection>();
}

#elif !defined(__EMSCRIPTEN__)

namespace {

// A build with no WebRTC: every call fails.
class NoConnection final : public WebRtcPeerConnection::Impl {
public:
    Result<void> initialize(const WebRtcConfiguration& /*configuration*/) override {
        return unsupported();
    }
    Result<std::shared_ptr<WebRtcDataChannel>>
    create_data_channel(std::string_view /*label*/,
                        const DataChannelOptions& /*options*/) override {
        return unsupported().error();
    }
    Result<void> create_offer() override { return unsupported(); }
    Result<void> set_local_description(std::string_view /*type*/,
                                       std::string_view /*sdp*/) override {
        return unsupported();
    }
    Result<void> set_remote_description(std::string_view /*type*/,
                                        std::string_view /*sdp*/) override {
        return unsupported();
    }
    Result<void> add_ice_candidate(std::string_view /*media*/, int /*index*/,
                                   std::string_view /*name*/) override {
        return unsupported();
    }
    void poll() override {}
    void close() override {}
    [[nodiscard]] WebRtcPeerConnection::ConnectionState connection_state() const override {
        return WebRtcPeerConnection::ConnectionState::Closed;
    }
    [[nodiscard]] WebRtcPeerConnection::GatheringState gathering_state() const override {
        return WebRtcPeerConnection::GatheringState::New;
    }
    [[nodiscard]] WebRtcPeerConnection::SignalingState signaling_state() const override {
        return WebRtcPeerConnection::SignalingState::Closed;
    }

private:
    static Result<void> unsupported() {
        return make_error(ErrorCode::PlatformFailure, "this build has no WebRTC");
    }
};

} // namespace

bool webrtc_supported() {
    return false;
}

std::unique_ptr<WebRtcPeerConnection::Impl> make_webrtc_backend() {
    return std::make_unique<NoConnection>();
}

#endif

} // namespace slash::net
