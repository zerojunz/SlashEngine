#include "slash/importer/graph_translate.hpp"
#include "slash/library/team_security.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace slash::library;
using namespace slash::importer;

std::filesystem::path make_unique_temp_dir(std::string_view prefix) {
    static std::atomic<std::uint64_t> seq{0U};
    const auto ts = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::uint64_t id = seq.fetch_add(1U, std::memory_order_relaxed);
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        (std::string(prefix) + "_" + std::to_string(ts) + "_" + std::to_string(id));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

TEST_CASE("Team Server TLS config, OIDC HMAC-SHA256 RBAC, chunked transfer, and IP approval gate") {
    const std::filesystem::path dir = make_unique_temp_dir("slash_tls_test");
    const std::filesystem::path cert = dir / "server.crt";
    const std::filesystem::path key = dir / "server.key";
    {
        std::ofstream c(cert, std::ios::binary);
        c << "-----BEGIN CERTIFICATE-----\nTEST\n-----END CERTIFICATE-----\n";
        std::ofstream k(key, std::ios::binary);
        k << "-----BEGIN PRIVATE KEY-----\nTEST\n-----END PRIVATE KEY-----\n";
    }

    TlsServerConfig tls;
    tls.enabled = true;
    tls.cert_pem_path = cert.string();
    tls.key_pem_path = key.string();
    CHECK(validate_tls_config(tls).ok());
    tls.require_client_cert = true;
    CHECK_FALSE(validate_tls_config(tls).ok());

    OidcPolicy empty_policy;
    TeamAuthPolicy bad_auth(empty_policy);
    OidcIdentity admin;
    admin.subject = "alice";
    admin.issuer = "https://sso.studio.local";
    admin.audience = "slash-team-server";
    admin.expires_at_unix = 2000U;
    admin.role = TeamRole::Admin;
    CHECK(bad_auth.issue_signed_token(admin).empty());
    CHECK_FALSE(bad_auth.verify_token("alice|i|a|2000|admin.deadbeef", 1000U).ok());

    OidcPolicy policy;
    policy.expected_issuer = "https://sso.studio.local";
    policy.expected_audience = "slash-team-server";
    policy.signing_secret = "super_secret_hmac_key";
    TeamAuthPolicy auth(policy);

    const std::string tok = auth.issue_signed_token(admin);
    REQUIRE_FALSE(tok.empty());
    const auto verified = auth.verify_token(tok, 1500U);
    REQUIRE(verified.ok());
    CHECK(verified.value().subject == "alice");
    CHECK(verified.value().role == TeamRole::Admin);
    CHECK_FALSE(auth.verify_token(tok, 2500U).ok());
    std::string tampered = tok;
    tampered.back() = tampered.back() == 'a' ? 'b' : 'a';
    CHECK_FALSE(auth.verify_token(tampered, 1500U).ok());

    OidcIdentity bad_claim = admin;
    bad_claim.subject = "bad|subject";
    CHECK(auth.issue_signed_token(bad_claim).empty());

    CHECK(TeamAuthPolicy::role_allows(TeamRole::Admin, TeamOperation::DeleteAsset));
    CHECK_FALSE(TeamAuthPolicy::role_allows(TeamRole::Contributor, TeamOperation::ApproveIpGate));

    ChunkedAssetTransfer xfer;
    CHECK_FALSE(xfer.is_complete());
    std::vector<std::uint8_t> blob(5000U);
    for (std::size_t i = 0U; i < blob.size(); ++i) {
        blob[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);
    }
    std::vector<AssetChunk> chunks;
    const auto manifest = ChunkedAssetTransfer::split_blob("hero_mesh_v1", blob, 1024U, chunks);
    REQUIRE(manifest.ok());
    REQUIRE(chunks.size() == 5U);

    xfer.begin_receive(manifest.value());
    CHECK_FALSE(xfer.is_complete());
    for (const AssetChunk& c : chunks) {
        REQUIRE(xfer.receive_chunk(c).ok());
    }
    AssetChunk bad_dup = chunks[0];
    bad_dup.bytes[0] ^= 0xFFU;
    CHECK_FALSE(xfer.receive_chunk(bad_dup).ok());
    CHECK(xfer.is_complete());
    const auto assembled = xfer.finalize();
    REQUIRE(assembled.ok());
    CHECK(assembled.value() == blob);

    IpApprovalGate gate;
    IpApprovalRecord rec;
    rec.asset_id = "hero_mesh_v1";
    rec.generator_model = "gen-v1";
    rec.license_class = "commercial-cleared";
    gate.submit_for_review(rec);
    CHECK_FALSE(gate.is_approved_for_shipping("hero_mesh_v1"));

    OidcIdentity expired_admin = admin;
    expired_admin.expires_at_unix = 100U;
    CHECK_FALSE(
        gate.decide("hero_mesh_v1", expired_admin, IpApprovalStatus::Approved, "late", 500U).ok());
    CHECK_FALSE(gate.decide("hero_mesh_v1", admin, IpApprovalStatus::Pending, "noop", 1500U).ok());
    REQUIRE(gate.decide("hero_mesh_v1", admin, IpApprovalStatus::Approved, "cleared", 1500U).ok());
    CHECK(gate.is_approved_for_shipping("hero_mesh_v1"));
    CHECK_FALSE(
        gate.decide("hero_mesh_v1", admin, IpApprovalStatus::Rejected, "re-decide", 1600U).ok());

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("Importer shader graph and boundary-safe script/Blueprint translation") {
    std::vector<ExternalShaderNode> unity_nodes;
    unity_nodes.push_back({.id = "tex", .type = "SampleTexture2DNode", .inputs = {}});
    unity_nodes.push_back({.id = "mul", .type = "MultiplyNode", .inputs = {"tex", "missing_id"}});
    unity_nodes.push_back({.id = "custom", .type = "MyCustomNode", .inputs = {"mul"}});
    const ShaderGraphConversionResult sg =
        translate_shader_graph(SourceEngineKind::Unity, unity_nodes);
    CHECK(sg.mapped_count == 2U);
    CHECK(sg.fallback_count == 1U);
    CHECK(sg.diagnostics.size() == 2U);

    const std::string unity_cs = "void Update() {\n"
                                 "  float x = Input.GetAxis(\"H\") * Time.deltaTime;\n"
                                 "  float raw = Input.GetAxisRaw(\"H\") * Time.deltaTimeScale;\n"
                                 "  Debug.Log(\"hi\");\n"
                                 "  Debug.LogError(\"err\");\n"
                                 "  StartCoroutine(Fade());\n"
                                 "}\n";
    const ScriptTranslationResult cs_out = translate_script_unit(SourceEngineKind::Unity, unity_cs);
    CHECK(cs_out.translated_source.find("void on_tick(float dt)") != std::string::npos);
    CHECK(cs_out.translated_source.find("input.axis(\"H\")") != std::string::npos);
    CHECK(cs_out.translated_source.find("Input.GetAxisRaw") != std::string::npos);
    CHECK(cs_out.translated_source.find("Time.deltaTimeScale") != std::string::npos);
    CHECK(cs_out.translated_source.find("log.info(\"hi\")") != std::string::npos);
    CHECK(cs_out.translated_source.find("Debug.LogError") != std::string::npos);
    CHECK(cs_out.diagnostics.size() == 1U);

    const std::string gd = "func _ready():\n  print(1)\n  sprint(2)\n  await timer\n";
    const ScriptTranslationResult gd_out = translate_script_unit(SourceEngineKind::Godot, gd);
    CHECK(gd_out.translated_source.find("log.info(1)") != std::string::npos);
    CHECK(gd_out.translated_source.find("sprint(2)") != std::string::npos);
    CHECK(gd_out.diagnostics.size() == 1U);

    const std::string bp = "EventTick -> MyEventTickHandler -> K2Node_Latent\n";
    const ScriptTranslationResult bp_out = translate_script_unit(SourceEngineKind::Unreal, bp);
    CHECK(bp_out.translated_source.find("on_tick -> MyEventTickHandler") != std::string::npos);
    CHECK(bp_out.diagnostics.size() == 1U);
}

}
