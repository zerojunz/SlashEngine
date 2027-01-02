#pragma once

#include "slash/core/result.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace slash::library {

struct TlsServerConfig {
    bool enabled = false;
    std::string cert_pem_path;
    std::string key_pem_path;
    std::string client_ca_pem_path;
    bool require_tls13 = true;
    bool require_client_cert = false;
};

[[nodiscard]] Result<void> validate_tls_config(const TlsServerConfig& config);

enum class TeamRole : std::uint8_t { Viewer, Contributor, Approver, Admin };

enum class TeamOperation : std::uint8_t {
    ReadAsset,
    UploadAsset,
    DeleteAsset,
    ApproveIpGate,
    ManagePolicies
};

struct OidcIdentity {
    std::string subject;
    std::string issuer;
    std::string audience;
    std::uint64_t expires_at_unix = 0U;
    TeamRole role = TeamRole::Viewer;
};

struct OidcPolicy {
    std::string expected_issuer;
    std::string expected_audience;
    std::string signing_secret;
};

class TeamAuthPolicy {
public:
    explicit TeamAuthPolicy(OidcPolicy policy = {});

    [[nodiscard]] Result<OidcIdentity> verify_token(std::string_view token,
                                                    std::uint64_t now_unix) const;

    [[nodiscard]] static bool role_allows(TeamRole role, TeamOperation op) noexcept;

    [[nodiscard]] std::string issue_signed_token(const OidcIdentity& identity) const;

private:
    OidcPolicy policy_;
};

struct AssetChunk {
    std::uint32_t index = 0U;
    std::string sha256;
    std::vector<std::uint8_t> bytes;
};

struct ChunkedTransferManifest {
    std::string asset_id;
    std::string total_sha256;
    std::uint64_t total_bytes = 0U;
    std::uint32_t chunk_size = 0U;
    std::uint32_t chunk_count = 0U;
};

class ChunkedAssetTransfer {
public:
    [[nodiscard]] static Result<ChunkedTransferManifest>
    split_blob(std::string asset_id, const std::vector<std::uint8_t>& blob,
               std::uint32_t chunk_size, std::vector<AssetChunk>& out_chunks);

    void begin_receive(ChunkedTransferManifest manifest);
    [[nodiscard]] Result<void> receive_chunk(AssetChunk chunk);
    [[nodiscard]] bool is_complete() const noexcept;
    [[nodiscard]] Result<std::vector<std::uint8_t>> finalize() const;

private:
    ChunkedTransferManifest manifest_;
    std::map<std::uint32_t, AssetChunk> received_;
};

enum class IpApprovalStatus : std::uint8_t { Pending, Approved, Rejected };

struct IpApprovalRecord {
    std::string asset_id;
    std::string generator_model;
    std::string license_class;
    std::string prompt_hash;
    IpApprovalStatus status = IpApprovalStatus::Pending;
    std::string reviewer_subject;
    std::string decision_notes;
    std::uint64_t decided_at_unix = 0U;
};

class IpApprovalGate {
public:
    void submit_for_review(IpApprovalRecord record);
    [[nodiscard]] Result<void> decide(std::string_view asset_id, const OidcIdentity& reviewer,
                                      IpApprovalStatus status, std::string notes,
                                      std::uint64_t now_unix);
    [[nodiscard]] bool is_approved_for_shipping(std::string_view asset_id) const noexcept;
    [[nodiscard]] std::optional<IpApprovalRecord> find(std::string_view asset_id) const;

private:
    std::map<std::string, IpApprovalRecord, std::less<>> records_;
};

}
