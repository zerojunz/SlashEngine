#include "slash/library/team_security.hpp"

#include "slash/core/sha256.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

namespace slash::library {

namespace {

constexpr std::uint64_t kMaxTransferBytes = 256ULL * 1024ULL * 1024ULL;
constexpr std::uint32_t kMaxChunkBytes = 64U * 1024U * 1024U;

[[nodiscard]] bool is_valid_sha256_hex(std::string_view hex) noexcept {
    if (hex.size() != 64U) {
        return false;
    }
    return std::ranges::all_of(
        hex, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool constant_time_eq(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    unsigned int diff = 0U;
    for (std::size_t i = 0U; i < a.size(); ++i) {
        diff |= static_cast<unsigned int>(static_cast<unsigned char>(a[i])) ^
                static_cast<unsigned int>(static_cast<unsigned char>(b[i]));
    }
    return diff == 0U;
}

[[nodiscard]] std::string sha256_bytes(const std::vector<std::uint8_t>& data) {
    if (data.empty()) {
        return sha256_hex({});
    }
    return sha256_hex(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
}

[[nodiscard]] std::array<unsigned char, 32> hex_to_bytes32(std::string_view hex) noexcept {
    std::array<unsigned char, 32> out{};
    const auto nibble = [](char c) noexcept -> unsigned char {
        if (c >= '0' && c <= '9') {
            return static_cast<unsigned char>(c - '0');
        }
        if (c >= 'a' && c <= 'f') {
            return static_cast<unsigned char>(10 + (c - 'a'));
        }
        return 0U;
    };
    for (std::size_t i = 0U; i < 32U && (2U * i + 1U) < hex.size(); ++i) {
        out[i] = static_cast<unsigned char>((nibble(hex[2U * i]) << 4U) | nibble(hex[2U * i + 1U]));
    }
    return out;
}

[[nodiscard]] std::string hmac_sha256_hex(std::string_view key, std::string_view message) {
    std::array<unsigned char, 64> block_key{};
    if (key.size() > 64U) {
        const std::array<unsigned char, 32> hashed = hex_to_bytes32(sha256_hex(key));
        std::copy(hashed.begin(), hashed.end(), block_key.begin());
    } else {
        for (std::size_t i = 0U; i < key.size(); ++i) {
            block_key[i] = static_cast<unsigned char>(key[i]);
        }
    }
    std::array<char, 64> ipad{};
    std::array<char, 64> opad{};
    for (std::size_t i = 0U; i < 64U; ++i) {
        ipad[i] = static_cast<char>(block_key[i] ^ 0x36U);
        opad[i] = static_cast<char>(block_key[i] ^ 0x5CU);
    }

    Sha256 inner;
    inner.update(std::string_view(ipad.data(), ipad.size()));
    inner.update(message);
    const std::array<unsigned char, 32> inner_bytes = hex_to_bytes32(inner.hex());

    Sha256 outer;
    outer.update(std::string_view(opad.data(), opad.size()));
    outer.update(
        std::string_view(reinterpret_cast<const char*>(inner_bytes.data()), inner_bytes.size()));
    return outer.hex();
}

[[nodiscard]] bool is_valid_claim(std::string_view s) noexcept {
    if (s.empty() || s.find('|') != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(s, [](char c) noexcept {
        const auto uc = static_cast<unsigned char>(c);
        return uc >= 0x20U && uc != 0x7FU;
    });
}

[[nodiscard]] std::string_view role_to_string(TeamRole role) noexcept {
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

[[nodiscard]] std::optional<TeamRole> parse_role(std::string_view s) noexcept {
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

[[nodiscard]] bool is_readable_non_empty_file(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }
    char ch = '\0';
    in.read(&ch, 1);
    return in.gcount() == 1 && !in.bad();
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
    if (!is_readable_non_empty_file(config.cert_pem_path)) {
        return make_error(ErrorCode::NotFound,
                          "TLS certificate missing or unreadable: " + config.cert_pem_path);
    }
    if (!is_readable_non_empty_file(config.key_pem_path)) {
        return make_error(ErrorCode::NotFound,
                          "TLS private key missing or unreadable: " + config.key_pem_path);
    }
    if (config.require_client_cert || !config.client_ca_pem_path.empty()) {
        if (config.client_ca_pem_path.empty() ||
            !is_readable_non_empty_file(config.client_ca_pem_path)) {
            return make_error(ErrorCode::NotFound,
                              "mutual TLS requires a readable client_ca_pem_path");
        }
    }
    return {};
}

TeamAuthPolicy::TeamAuthPolicy(OidcPolicy policy) : policy_(std::move(policy)) {}

std::string TeamAuthPolicy::issue_signed_token(const OidcIdentity& identity) const {
    if (policy_.signing_secret.empty() || !is_valid_claim(identity.subject) ||
        !is_valid_claim(identity.issuer) || !is_valid_claim(identity.audience)) {
        return {};
    }
    std::string payload;
    payload.reserve(identity.subject.size() + identity.issuer.size() + identity.audience.size() +
                    32U);
    payload += identity.subject;
    payload += '|';
    payload += identity.issuer;
    payload += '|';
    payload += identity.audience;
    payload += '|';
    payload += std::to_string(identity.expires_at_unix);
    payload += '|';
    payload += role_to_string(identity.role);
    const std::string sig = hmac_sha256_hex(policy_.signing_secret, payload);
    return payload + "." + sig;
}

Result<OidcIdentity> TeamAuthPolicy::verify_token(std::string_view token,
                                                  std::uint64_t now_unix) const {
    if (policy_.signing_secret.empty() || policy_.expected_issuer.empty() ||
        policy_.expected_audience.empty()) {
        return make_error(ErrorCode::PermissionDenied,
                          "OIDC policy requires non-empty signing_secret, issuer, and audience");
    }
    const std::size_t dot = token.rfind('.');
    if (dot == std::string_view::npos || dot == 0U || dot + 1U >= token.size()) {
        return make_error(ErrorCode::PermissionDenied, "malformed OIDC token");
    }
    const std::string_view payload = token.substr(0U, dot);
    const std::string_view sig = token.substr(dot + 1U);
    const std::string expected_sig = hmac_sha256_hex(policy_.signing_secret, payload);
    if (!constant_time_eq(sig, expected_sig)) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token signature mismatch");
    }

    const auto parts = split_char(payload, '|');
    if (parts.size() != 5U) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token payload missing claims");
    }
    if (!is_valid_claim(parts[0]) || !is_valid_claim(parts[1]) || !is_valid_claim(parts[2])) {
        return make_error(ErrorCode::PermissionDenied, "OIDC token contains empty/invalid claims");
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
    if (parts[1] != policy_.expected_issuer) {
        return make_error(ErrorCode::PermissionDenied, "OIDC issuer mismatch");
    }
    if (parts[2] != policy_.expected_audience) {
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
    if (chunk_size == 0U || chunk_size > kMaxChunkBytes) {
        return make_error(ErrorCode::InvalidArgument, "chunk_size out of range");
    }
    if (blob.size() > kMaxTransferBytes) {
        return make_error(ErrorCode::InvalidArgument, "blob exceeds maximum transfer size");
    }
    const std::size_t expected_chunks =
        blob.empty() ? 0U : (blob.size() + chunk_size - 1U) / chunk_size;
    if (expected_chunks > std::numeric_limits<std::uint32_t>::max()) {
        return make_error(ErrorCode::InvalidArgument, "chunk count overflows uint32");
    }

    ChunkedTransferManifest m;
    m.asset_id = std::move(asset_id);
    m.total_sha256 = sha256_bytes(blob);
    m.total_bytes = blob.size();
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
    received_.clear();
    manifest_ = {};
    if (manifest.asset_id.empty() || manifest.chunk_size == 0U ||
        manifest.chunk_size > kMaxChunkBytes || manifest.total_bytes > kMaxTransferBytes ||
        !is_valid_sha256_hex(manifest.total_sha256)) {
        return;
    }
    const std::uint64_t expected_chunks =
        manifest.total_bytes == 0U
            ? 0ULL
            : (manifest.total_bytes + manifest.chunk_size - 1ULL) / manifest.chunk_size;
    if (expected_chunks != manifest.chunk_count) {
        return;
    }
    manifest_ = std::move(manifest);
}

Result<void> ChunkedAssetTransfer::receive_chunk(AssetChunk chunk) {
    if (manifest_.asset_id.empty()) {
        return make_error(ErrorCode::InvalidArgument, "transfer manifest not initialized");
    }
    if (chunk.index >= manifest_.chunk_count) {
        return make_error(ErrorCode::InvalidArgument, "chunk index out of range");
    }
    if (chunk.bytes.size() > manifest_.chunk_size) {
        return make_error(ErrorCode::InvalidArgument, "chunk payload exceeds manifest chunk_size");
    }
    if (!is_valid_sha256_hex(chunk.sha256) || sha256_bytes(chunk.bytes) != chunk.sha256) {
        return make_error(ErrorCode::InvalidArgument, "chunk SHA-256 checksum mismatch");
    }
    if (const auto it = received_.find(chunk.index); it != received_.end()) {
        if (it->second.sha256 != chunk.sha256 || it->second.bytes != chunk.bytes) {
            return make_error(ErrorCode::Conflict, "conflicting duplicate chunk payload");
        }
        return {};
    }
    received_.emplace(chunk.index, std::move(chunk));
    return {};
}

bool ChunkedAssetTransfer::is_complete() const noexcept {
    return !manifest_.asset_id.empty() &&
           received_.size() == static_cast<std::size_t>(manifest_.chunk_count);
}

Result<std::vector<std::uint8_t>> ChunkedAssetTransfer::finalize() const {
    if (!is_complete()) {
        return make_error(ErrorCode::InvalidArgument, "incomplete chunked transfer");
    }
    if (manifest_.total_bytes > kMaxTransferBytes ||
        manifest_.total_bytes > std::numeric_limits<std::size_t>::max()) {
        return make_error(ErrorCode::InvalidArgument, "transfer size exceeds limit");
    }
    std::vector<std::uint8_t> out;
    out.reserve(manifest_.total_bytes);
    for (std::uint32_t i = 0U; i < manifest_.chunk_count; ++i) {
        const auto it = received_.find(i);
        if (it == received_.end()) {
            return make_error(ErrorCode::InvalidArgument, "missing chunk during finalize");
        }
        out.insert(out.end(), it->second.bytes.begin(), it->second.bytes.end());
    }
    if (out.size() != manifest_.total_bytes) {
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
    if (reviewer.subject.empty()) {
        return make_error(ErrorCode::PermissionDenied, "reviewer subject must not be empty");
    }
    if (reviewer.expires_at_unix <= now_unix) {
        return make_error(ErrorCode::PermissionDenied, "reviewer identity expired");
    }
    if (status == IpApprovalStatus::Pending) {
        return make_error(ErrorCode::InvalidArgument,
                          "IP gate decision must be Approved or Rejected");
    }
    if (!TeamAuthPolicy::role_allows(reviewer.role, TeamOperation::ApproveIpGate)) {
        return make_error(ErrorCode::PermissionDenied,
                          "reviewer role does not permit IP gate approval");
    }
    const auto it = records_.find(asset_id);
    if (it == records_.end()) {
        return make_error(ErrorCode::NotFound, "asset not submitted to IP approval gate");
    }
    if (it->second.status != IpApprovalStatus::Pending) {
        return make_error(ErrorCode::Conflict, "IP gate record has already been decided");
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
