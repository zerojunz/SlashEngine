#pragma once

#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::services {

enum class LiveOpsPlatform : std::uint8_t {
    GameCenter,
    GooglePlayGames,
    StoreKit2,
    Steamworks,
    EpicOnlineServices,
};

struct PlatformIdentity {
    LiveOpsPlatform platform = LiveOpsPlatform::Steamworks;
    std::string player_id;
    std::string display_name;
    std::string auth_token;
    bool authenticated = false;
};

struct StoreKit2Transaction {
    std::string transaction_id;
    std::string original_transaction_id;
    std::string product_id;
    std::string bundle_id;
    std::string environment;
    std::uint64_t purchase_date_ms = 0U;
    bool revoked = false;
};

[[nodiscard]] Result<StoreKit2Transaction>
verify_storekit2_jws_payload(std::string_view jws_compact, std::string_view expected_bundle_id);

enum class CloudConflictPolicy : std::uint8_t {
    PreferNewestTimestamp,
    PreferLocal,
    PreferRemote,
    ManualMerge,
};

struct CloudSaveSlot {
    std::string slot_id;
    std::uint64_t revision = 0U;
    std::uint64_t modified_epoch_ms = 0U;
    std::string sha256;
    std::string payload;
};

struct CloudSyncDecision {
    enum class Action : std::uint8_t { KeepLocal, UseRemote, UploadLocal, ConflictPending };
    Action action = Action::KeepLocal;
    CloudSaveSlot resolved;
};

[[nodiscard]] CloudSyncDecision resolve_cloud_save_conflict(
    const CloudSaveSlot& local_slot, const CloudSaveSlot& remote_slot,
    CloudConflictPolicy policy = CloudConflictPolicy::PreferNewestTimestamp);

struct MatchmakingCriteria {
    std::string region;
    std::string game_mode;
    int min_skill = 0;
    int max_skill = 10000;
    std::uint32_t max_players = 8U;
    bool allow_crossplay = true;
};

struct LobbyDescriptor {
    std::string lobby_id;
    std::string host_player_id;
    std::string region;
    std::string game_mode;
    int average_skill = 1000;
    std::uint32_t max_players = 8U;
    bool crossplay = true;
    std::vector<std::string> members;
    std::map<std::string, std::string> attributes;
};

class MatchmakingService {
public:
    [[nodiscard]] Result<LobbyDescriptor> create_lobby(const std::string& host_player_id,
                                                       const MatchmakingCriteria& criteria,
                                                       int host_skill = 1000);
    [[nodiscard]] Result<LobbyDescriptor> join_lobby(const std::string& lobby_id,
                                                     const std::string& player_id);
    bool leave_lobby(const std::string& lobby_id, const std::string& player_id);
    [[nodiscard]] std::vector<LobbyDescriptor> find_matches(const MatchmakingCriteria& criteria,
                                                            int player_skill) const;
    [[nodiscard]] std::optional<LobbyDescriptor> find_lobby(std::string_view lobby_id) const;

private:
    std::uint64_t next_lobby_seq_ = 1U;
    std::map<std::string, LobbyDescriptor, std::less<>> lobbies_;
};

struct CrashReportEnvelope {
    std::string event_id;
    std::string release_version;
    std::string platform;
    std::string build_id;
    std::string minidump_sha256;
    std::size_t minidump_bytes = 0U;
    std::map<std::string, std::string> tags;
    std::uint64_t timestamp_epoch_ms = 0U;
};

struct CrashTransportConfig {
    std::string dsn_url;
    std::string release_version;
    std::string environment = "production";
    std::size_t max_minidump_bytes = 16U * 1024U * 1024U;
    bool user_consent_granted = false;
};

[[nodiscard]] Result<CrashReportEnvelope>
build_crash_envelope(const CrashTransportConfig& config, std::string_view platform,
                     std::string_view build_id, std::string_view minidump_bytes,
                     const std::map<std::string, std::string>& tags = {},
                     std::uint64_t timestamp_epoch_ms = 0U);

[[nodiscard]] json::Value crash_envelope_to_json(const CrashReportEnvelope& envelope);

}
