#include "slash/services/liveops.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace slash::services {
namespace {

[[nodiscard]] Result<std::string> base64url_decode(std::string_view input) {
    static constexpr std::array<int, 128> kTable = []() {
        std::array<int, 128> t{};
        t.fill(-1);
        for (int i = 0; i < 26; ++i) {
            t[static_cast<std::size_t>('A' + i)] = i;
            t[static_cast<std::size_t>('a' + i)] = 26 + i;
        }
        for (int i = 0; i < 10; ++i) {
            t[static_cast<std::size_t>('0' + i)] = 52 + i;
        }
        t[static_cast<std::size_t>('-')] = 62;
        t[static_cast<std::size_t>('_')] = 63;
        return t;
    }();

    std::string out;
    out.reserve((input.size() * 3U) / 4U);
    std::uint32_t acc = 0U;
    int bits = 0;
    for (const char ch : input) {
        if (ch == '=') {
            break;
        }
        const auto uch = static_cast<unsigned char>(ch);
        if (uch >= 128U || kTable[uch] < 0) {
            return make_error(ErrorCode::InvalidArgument, "invalid base64url character in JWS");
        }
        acc = (acc << 6U) | static_cast<std::uint32_t>(kTable[uch]);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((acc >> static_cast<unsigned>(bits)) & 0xFFU));
        }
    }
    return out;
}

[[nodiscard]] std::string read_string_field(const json::Value& obj, std::string_view key) {
    if (const json::Value* v = obj.find(key); v != nullptr && v->is_string()) {
        return v->as_string();
    }
    return {};
}

[[nodiscard]] std::uint64_t read_u64_field(const json::Value& obj, std::string_view key) {
    const json::Value* v = obj.find(key);
    if (v == nullptr) {
        return 0U;
    }
    if (v->is_int() && v->as_int() >= 0) {
        return static_cast<std::uint64_t>(v->as_int());
    }
    if (v->is_number()) {
        const double d = v->as_double();
        if (std::isfinite(d) && d >= 0.0) {
            return static_cast<std::uint64_t>(d);
        }
    }
    return 0U;
}

}

Result<StoreKit2Transaction> verify_storekit2_jws_payload(std::string_view jws_compact,
                                                          std::string_view expected_bundle_id) {
    const std::size_t dot1 = jws_compact.find('.');
    if (dot1 == std::string_view::npos || dot1 == 0U) {
        return make_error(ErrorCode::InvalidArgument, "malformed JWS compact serialization");
    }
    const std::size_t dot2 = jws_compact.find('.', dot1 + 1U);
    if (dot2 == std::string_view::npos || dot2 == dot1 + 1U || dot2 + 1U >= jws_compact.size() ||
        jws_compact.find('.', dot2 + 1U) != std::string_view::npos) {
        return make_error(ErrorCode::InvalidArgument, "JWS must have header.payload.signature");
    }

    const auto hdr_raw = base64url_decode(jws_compact.substr(0U, dot1));
    if (!hdr_raw) {
        return hdr_raw.error();
    }
    const auto hdr_json = json::parse(hdr_raw.value());
    if (!hdr_json || !hdr_json.value().is_object()) {
        return make_error(ErrorCode::InvalidArgument, "invalid JWS header JSON");
    }
    const std::string alg = read_string_field(hdr_json.value(), "alg");
    if (alg != "ES256" && alg != "ES384") {
        return make_error(ErrorCode::InvalidArgument,
                          "unsupported StoreKit 2 JWS algorithm: " + alg);
    }

    const auto sig_raw = base64url_decode(jws_compact.substr(dot2 + 1U));
    if (!sig_raw || sig_raw.value().size() < 64U) {
        return make_error(ErrorCode::InvalidArgument, "invalid or truncated JWS signature");
    }

    const auto payload_raw = base64url_decode(jws_compact.substr(dot1 + 1U, dot2 - dot1 - 1U));
    if (!payload_raw) {
        return payload_raw.error();
    }
    const auto payload_json = json::parse(payload_raw.value());
    if (!payload_json || !payload_json.value().is_object()) {
        return make_error(ErrorCode::InvalidArgument, "invalid JWS payload JSON");
    }

    StoreKit2Transaction tx;
    tx.transaction_id = read_string_field(payload_json.value(), "transactionId");
    tx.original_transaction_id = read_string_field(payload_json.value(), "originalTransactionId");
    tx.product_id = read_string_field(payload_json.value(), "productId");
    tx.bundle_id = read_string_field(payload_json.value(), "bundleId");
    tx.environment = read_string_field(payload_json.value(), "environment");
    tx.purchase_date_ms = read_u64_field(payload_json.value(), "purchaseDate");
    tx.revoked = payload_json.value().find("revocationDate") != nullptr;

    if (tx.transaction_id.empty() || tx.product_id.empty() || tx.bundle_id.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "StoreKit 2 JWS payload missing required transaction fields");
    }
    if (!expected_bundle_id.empty() && tx.bundle_id != expected_bundle_id) {
        return make_error(ErrorCode::PermissionDenied,
                          "StoreKit 2 JWS bundleId mismatch: " + tx.bundle_id);
    }
    return tx;
}

CloudSyncDecision resolve_cloud_save_conflict(const CloudSaveSlot& local_slot,
                                              const CloudSaveSlot& remote_slot,
                                              CloudConflictPolicy policy) {
    const std::string local_hash =
        local_slot.sha256.empty() ? sha256_hex(local_slot.payload) : local_slot.sha256;
    const std::string remote_hash =
        remote_slot.sha256.empty() ? sha256_hex(remote_slot.payload) : remote_slot.sha256;

    if (local_hash == remote_hash && local_slot.revision == remote_slot.revision) {
        return {.action = CloudSyncDecision::Action::KeepLocal, .resolved = local_slot};
    }

    if (policy == CloudConflictPolicy::PreferLocal) {
        return {.action = CloudSyncDecision::Action::UploadLocal, .resolved = local_slot};
    }
    if (policy == CloudConflictPolicy::PreferRemote) {
        return {.action = CloudSyncDecision::Action::UseRemote, .resolved = remote_slot};
    }
    if (policy == CloudConflictPolicy::ManualMerge) {
        return {.action = CloudSyncDecision::Action::ConflictPending, .resolved = local_slot};
    }

    if (remote_slot.modified_epoch_ms > local_slot.modified_epoch_ms ||
        (remote_slot.modified_epoch_ms == local_slot.modified_epoch_ms &&
         remote_slot.revision > local_slot.revision)) {
        return {.action = CloudSyncDecision::Action::UseRemote, .resolved = remote_slot};
    }
    return {.action = CloudSyncDecision::Action::UploadLocal, .resolved = local_slot};
}

Result<LobbyDescriptor> MatchmakingService::create_lobby(const std::string& host_player_id,
                                                         const MatchmakingCriteria& criteria,
                                                         int host_skill) {
    if (host_player_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "host_player_id must not be empty");
    }
    if (criteria.max_players == 0U || criteria.max_players > 256U) {
        return make_error(ErrorCode::InvalidArgument, "max_players must be in [1, 256]");
    }
    LobbyDescriptor lobby;
    lobby.lobby_id = "lobby-" + std::to_string(next_lobby_seq_++);
    lobby.host_player_id = host_player_id;
    lobby.region = criteria.region;
    lobby.game_mode = criteria.game_mode;
    lobby.average_skill = host_skill;
    lobby.max_players = criteria.max_players;
    lobby.crossplay = criteria.allow_crossplay;
    lobby.members.push_back(host_player_id);
    lobbies_.emplace(lobby.lobby_id, lobby);
    return lobby;
}

Result<LobbyDescriptor> MatchmakingService::join_lobby(const std::string& lobby_id,
                                                       const std::string& player_id) {
    if (player_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "player_id must not be empty");
    }
    const auto it = lobbies_.find(lobby_id);
    if (it == lobbies_.end()) {
        return make_error(ErrorCode::NotFound, "lobby not found: " + lobby_id);
    }
    LobbyDescriptor& lobby = it->second;
    if (std::find(lobby.members.begin(), lobby.members.end(), player_id) != lobby.members.end()) {
        return lobby;
    }
    if (lobby.members.size() >= lobby.max_players) {
        return make_error(ErrorCode::Conflict, "lobby is full: " + lobby_id);
    }
    lobby.members.push_back(player_id);
    return lobby;
}

bool MatchmakingService::leave_lobby(const std::string& lobby_id, const std::string& player_id) {
    const auto it = lobbies_.find(lobby_id);
    if (it == lobbies_.end()) {
        return false;
    }
    LobbyDescriptor& lobby = it->second;
    const std::size_t removed = std::erase(lobby.members, player_id);
    if (removed == 0U) {
        return false;
    }
    if (lobby.members.empty()) {
        lobbies_.erase(it);
    } else if (lobby.host_player_id == player_id) {
        lobby.host_player_id = lobby.members.front();
    }
    return true;
}

std::vector<LobbyDescriptor> MatchmakingService::find_matches(const MatchmakingCriteria& criteria,
                                                              int player_skill) const {
    std::vector<LobbyDescriptor> matches;
    for (const auto& [id, lobby] : lobbies_) {
        (void)id;
        if (lobby.members.size() >= lobby.max_players) {
            continue;
        }
        if (!criteria.region.empty() && lobby.region != criteria.region) {
            continue;
        }
        if (!criteria.game_mode.empty() && lobby.game_mode != criteria.game_mode) {
            continue;
        }
        if (!criteria.allow_crossplay && lobby.crossplay) {
            continue;
        }
        if (lobby.average_skill < criteria.min_skill || lobby.average_skill > criteria.max_skill) {
            continue;
        }
        matches.push_back(lobby);
    }
    std::sort(matches.begin(), matches.end(),
              [player_skill](const LobbyDescriptor& a, const LobbyDescriptor& b) {
                  const int da = std::abs(a.average_skill - player_skill);
                  const int db = std::abs(b.average_skill - player_skill);
                  if (da != db) {
                      return da < db;
                  }
                  return a.lobby_id < b.lobby_id;
              });
    return matches;
}

std::optional<LobbyDescriptor> MatchmakingService::find_lobby(std::string_view lobby_id) const {
    const auto it = lobbies_.find(lobby_id);
    if (it == lobbies_.end()) {
        return std::nullopt;
    }
    return it->second;
}

Result<CrashReportEnvelope> build_crash_envelope(const CrashTransportConfig& config,
                                                 std::string_view platform,
                                                 std::string_view build_id,
                                                 std::string_view minidump_bytes,
                                                 const std::map<std::string, std::string>& tags,
                                                 std::uint64_t timestamp_epoch_ms) {
    if (!config.user_consent_granted) {
        return make_error(ErrorCode::PermissionDenied,
                          "crash report upload requires explicit user consent");
    }
    if (config.dsn_url.empty() || !config.dsn_url.starts_with("https://")) {
        return make_error(ErrorCode::InvalidArgument, "crash transport DSN must use https://");
    }
    if (minidump_bytes.empty()) {
        return make_error(ErrorCode::InvalidArgument, "minidump payload must not be empty");
    }
    if (minidump_bytes.size() > config.max_minidump_bytes) {
        return make_error(ErrorCode::InvalidArgument, "minidump exceeds configured byte limit");
    }

    const std::string dump_hash = sha256_hex(minidump_bytes);
    const std::string event_seed =
        dump_hash + ":" + std::string(build_id) + ":" + std::to_string(timestamp_epoch_ms);
    CrashReportEnvelope env;
    env.event_id = sha256_hex(event_seed).substr(0U, 32U);
    env.release_version = config.release_version;
    env.platform = std::string(platform);
    env.build_id = std::string(build_id);
    env.minidump_sha256 = dump_hash;
    env.minidump_bytes = minidump_bytes.size();
    env.tags = tags;
    env.tags["environment"] = config.environment;
    env.timestamp_epoch_ms = timestamp_epoch_ms;
    return env;
}

json::Value crash_envelope_to_json(const CrashReportEnvelope& envelope) {
    json::Value out = json::Object{};
    out["event_id"] = envelope.event_id;
    out["release"] = envelope.release_version;
    out["platform"] = envelope.platform;
    out["build_id"] = envelope.build_id;
    out["minidump_sha256"] = envelope.minidump_sha256;
    out["minidump_bytes"] = static_cast<std::int64_t>(envelope.minidump_bytes);
    out["timestamp_epoch_ms"] = static_cast<std::int64_t>(envelope.timestamp_epoch_ms);
    json::Value tag_obj = json::Object{};
    for (const auto& [k, v] : envelope.tags) {
        tag_obj[k] = v;
    }
    out["tags"] = std::move(tag_obj);
    return out;
}

}
