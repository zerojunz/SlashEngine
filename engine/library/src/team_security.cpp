#include "slash/library/team_security.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <utility>

namespace slash::library {

namespace {

[[nodiscard]] std::string sha256_bytes(const std::vector<std::uint8_t>& data) {
    return sha256_hex(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

[[nodiscard]] std::string role_to_string(TeamRole role) {
    switch (role) {
    case TeamRole::Viewer:
        return "viewer";
    case TeamRole::Contributor:
        return "contributor";
    case TeamRole::Approver:
        return "approver";
    case TeamRole::Admin:
        return "admin";
    }
    return "viewer";
}

[[nodiscard]] std::optional<TeamRole> parse_role(std::string_view s) {
    if (s == "viewer") {
        return TeamRole::Viewer;
    }
    if (s == "contributor") {
        return TeamRole::Contributor;
    }
    if (s == "approver") {
        return TeamRole::Approver;
    }
    if (s == "admin") {
        return TeamRole::Admin;
    }
    return std::nullopt;
}

[[nodiscard]] std::vector<std::string_view> split_char(std::string_view sv, char delim) {
    std::vector<std::string_view> parts;
    std::size_t pos = 0U;
    while (pos <= sv.size()) {
        const std::size_t next = sv.find(delim, pos);
        if (next == std::string_view::npos) {
            parts.push_back(sv.substr(pos));
            break;
        }
        parts.push_back(sv.substr(pos, next - pos));
        pos = next + 1U;
    }
    return parts;
}

}

Result<void> validate_tls_config(const TlsServerConfig& config) {
    if (!config.enabled) {
        return {};
    }
    if (config.cert_pem_path.empty() || config.key_pem_path.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "TLS enabled requires non-empty cert_pem_path and key_pem_path");
    }
    std::error_code ec;
    if (!std::filesystem::is_regular_file(config.cert_pem_path, ec) || ec) {
        return make_error(ErrorCode::NotFound,
                          "TLS certificate not found: " + config.cert_pem_path);
    }
    ec.clear();
    if (!std::filesystem::is_regular_file(config.key_pem_path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "TLS private key not found: " + config.key_pem_path);
    }
    if (config.require_client_cert) {
        ec.clear();
        if (config.client_ca_pem_path.empty() ||
            !std::filesystem::is_regular_file(config.client_ca_pem_path, ec) || ec) {
            return make_error(ErrorCode::NotFound,
                              "mutual TLS requires an existing client_ca_pem_path");
        }
    }
    return {};
}

TeamAuthPolicy::TeamAuthPolicy(OidcPolicy policy) : policy_(std::move(policy)) {}

std::string TeamAuthPolicy::issue_signed_token(const OidcIdentity& identity) const {
    const std::string payload = identity.subject + "|" + identity.issuer + "|" + identity.audience +
                                "|" + std::to_string(identity.expires_at_unix) + "|" +
                                role_to_string(identity.role);
    const std::string sig = sha256_hex(payload + "|" + policy_.signing_secret);
    return payload + "." + sig;
}

Result<OidcIdentity> TeamAuthPolicy::verify_token(std::string_view token,
                                                  std::uint64_t now_unix) const {
    const std::size_t dot = token.rfind('.');
    if (dot == std::string_view::npos || dot == 0U || dot + 1U >= token.size()) {
        return make_error(ErrorCode::PermissionDenied, "malformed OIDC token");
    }
    const std::string_view payload = token.substr(0U, dot);
    const std::string_view sig = token.substr(dot + 1U);
    const std::string expected_sig =
        sha256_hex(std::string(payload) + "|" + policy_.signing_secret);
    if (sig != expected_sig) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token signature mismatch");
    }

    const auto parts = split_char(payload, '|');
    if (parts.size() != 5U) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token payload missing claims");
    }

    std::uint64_t exp = 0U;
    const auto [ptr, ec] = std::from_chars(parts[3].data(), parts[3].data() + parts[3].size(), exp);
    if (ec != std::errc{} || ptr != parts[3].data() + parts[3].size()) {
        return make_error(ErrorCode::PermissionDenied, "invalid OIDC exp claim");
    }
    if (exp <= now_unix) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token expired");
    }

    const auto role = parse_role(parts[4]);
    if (!role.has_value()) {
        return make_error(ErrorCode::PermissionDenied, "unknown RBAC role claim");
    }
    if (!policy_.expected_issuer.empty() && parts[1] != policy_.expected_issuer) {
        return make_error(ErrorCode::PermissionDenied, "OIDC issuer mismatch");
    }
    if (!policy_.expected_audience.empty() && parts[2] != policy_.expected_audience) {
        return make_error(ErrorCode::PermissionDenied, "OIDC audience mismatch");
    }

    OidcIdentity id;
    id.subject = std::string(parts[0]);
    id.issuer = std::string(parts[1]);
    id.audience = std::string(parts[2]);
    id.expires_at_unix = exp;
    id.role = *role;
    return id;
}

bool TeamAuthPolicy::role_allows(TeamRole role, TeamOperation op) noexcept {
    switch (op) {
    case TeamOperation::ReadAsset:
        return true;
    case TeamOperation::UploadAsset:
        return role == TeamRole::Contributor || role == TeamRole::Approver ||
               role == TeamRole::Admin;
    case TeamOperation::DeleteAsset:
        return role == TeamRole::Admin;
    case TeamOperation::ApproveIpGate:
        return role == TeamRole::Approver || role == TeamRole::Admin;
    case TeamOperation::ManagePolicies:
        return role == TeamRole::Admin;
    }
    return false;
}

Result<ChunkedTransferManifest>
ChunkedAssetTransfer::split_blob(std::string asset_id, const std::vector<std::uint8_t>& blob,
                                 std::uint32_t chunk_size, std::vector<AssetChunk>& out_chunks) {
    out_chunks.clear();
    if (asset_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "asset_id must not be empty");
    }
    if (chunk_size == 0U || chunk_size > 64U * 1024U * 1024U) {
        return make_error(ErrorCode::InvalidArgument, "chunk_size out of range");
    }
    ChunkedTransferManifest m;
    m.asset_id = std::move(asset_id);
    m.total_sha256 = sha256_bytes(blob);
    m.total_bytes = static_cast<std::uint64_t>(blob.size());
    m.chunk_size = chunk_size;

    if (blob.empty()) {
        m.chunk_count = 0U;
        return m;
    }

    std::size_t offset = 0U;
    std::uint32_t idx = 0U;
    while (offset < blob.size()) {
        const std::size_t take = std::min<std::size_t>(chunk_size, blob.size() - offset);
        AssetChunk c;
        c.index = idx++;
        c.bytes.assign(blob.begin() + static_cast<std::ptrdiff_t>(offset),
                       blob.begin() + static_cast<std::ptrdiff_t>(offset + take));
        c.sha256 = sha256_bytes(c.bytes);
        out_chunks.push_back(std::move(c));
        offset += take;
    }
    m.chunk_count = idx;
    return m;
}

void ChunkedAssetTransfer::begin_receive(ChunkedTransferManifest manifest) {
    manifest_ = std::move(manifest);
    received_.clear();
}

Result<void> ChunkedAssetTransfer::receive_chunk(AssetChunk chunk) {
    if (chunk.index >= manifest_.chunk_count) {
        return make_error(ErrorCode::InvalidArgument, "chunk index out of range");
    }
    if (sha256_bytes(chunk.bytes) != chunk.sha256) {
        return make_error(ErrorCode::InvalidArgument, "chunk SHA-256 checksum mismatch");
    }
    received_[chunk.index] = std::move(chunk);
    return {};
}

bool ChunkedAssetTransfer::is_complete() const noexcept {
    return received_.size() == static_cast<std::size_t>(manifest_.chunk_count);
}

Result<std::vector<std::uint8_t>> ChunkedAssetTransfer::finalize() const {
    if (!is_complete()) {
        return make_error(ErrorCode::InvalidArgument, "incomplete chunked transfer");
    }
    std::vector<std::uint8_t> out;
    out.reserve(static_cast<std::size_t>(manifest_.total_bytes));
    for (std::uint32_t i = 0U; i < manifest_.chunk_count; ++i) {
        const auto it = received_.find(i);
        if (it == received_.end()) {
            return make_error(ErrorCode::InvalidArgument, "missing chunk during finalize");
        }
        out.insert(out.end(), it->second.bytes.begin(), it->second.bytes.end());
    }
    if (static_cast<std::uint64_t>(out.size()) != manifest_.total_bytes) {
        return make_error(ErrorCode::InvalidArgument, "reassembled byte length mismatch");
    }
    if (sha256_bytes(out) != manifest_.total_sha256) {
        return make_error(ErrorCode::InvalidArgument, "reassembled SHA-256 mismatch");
    }
    return out;
}

void IpApprovalGate::submit_for_review(IpApprovalRecord record) {
    if (record.asset_id.empty()) {
        return;
    }
    record.status = IpApprovalStatus::Pending;
    std::string key = record.asset_id;
    records_.insert_or_assign(std::move(key), std::move(record));
}

Result<void> IpApprovalGate::decide(std::string_view asset_id, const OidcIdentity& reviewer,
                                    IpApprovalStatus status, std::string notes,
                                    std::uint64_t now_unix) {
    if (!TeamAuthPolicy::role_allows(reviewer.role, TeamOperation::ApproveIpGate)) {
        return make_error(ErrorCode::PermissionDenied,
                          "reviewer role does not permit IP gate approval");
    }
    const auto it = records_.find(asset_id);
    if (it == records_.end()) {
        return make_error(ErrorCode::NotFound, "asset not submitted to IP approval gate");
    }
    it->second.status = status;
    it->second.reviewer_subject = reviewer.subject;
    it->second.decision_notes = std::move(notes);
    it->second.decided_at_unix = now_unix;
    return {};
}

bool IpApprovalGate::is_approved_for_shipping(std::string_view asset_id) const noexcept {
    const auto it = records_.find(asset_id);
    return it != records_.end() && it->second.status == IpApprovalStatus::Approved;
}

std::optional<IpApprovalRecord> IpApprovalGate::find(std::string_view asset_id) const {
    const auto it = records_.find(asset_id);
    if (it == records_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}
