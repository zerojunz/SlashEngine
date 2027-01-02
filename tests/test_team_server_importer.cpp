#include "slash/importer/graph_translate.hpp"
#include "slash/library/team_security.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

using namespace slash::library;
using namespace slash::importer;

TEST_CASE("TeamServer security validates TLS, OIDC/RBAC tokens, chunked binary transfers, and IP "
          "approval gate") {
    TlsServerConfig tls;
    tls.enabled = true;
    CHECK_FALSE(validate_tls_config(tls).ok());

    const auto tmp = std::filesystem::temp_directory_path() / "slash_tls_test";
    std::filesystem::create_directories(tmp);
    const auto cert = tmp / "cert.pem";
    const auto key = tmp / "key.pem";
    {
        std::ofstream(cert) << "CERT";
        std::ofstream(key) << "KEY";
    }
    tls.cert_pem_path = cert.string();
    tls.key_pem_path = key.string();
    CHECK(validate_tls_config(tls).ok());
    std::filesystem::remove_all(tmp);

    OidcPolicy pol;
    pol.expected_issuer = "https://sso.studio.example";
    pol.expected_audience = "slash-team-library";
    pol.signing_secret = "unit-test-secret";
    TeamAuthPolicy auth(pol);

    OidcIdentity artist;
    artist.subject = "user-artist-1";
    artist.issuer = pol.expected_issuer;
    artist.audience = pol.expected_audience;
    artist.expires_at_unix = 2000U;
    artist.role = TeamRole::Contributor;

    const std::string token = auth.issue_signed_token(artist);
    const auto ok_id = auth.verify_token(token, 1500U);
    REQUIRE(ok_id.ok());
    CHECK(ok_id.value().role == TeamRole::Contributor);
    CHECK(TeamAuthPolicy::role_allows(ok_id.value().role, TeamOperation::UploadAsset));
    CHECK_FALSE(TeamAuthPolicy::role_allows(ok_id.value().role, TeamOperation::ApproveIpGate));
    CHECK_FALSE(auth.verify_token(token, 2500U).ok());

    std::vector<std::uint8_t> blob(2500U);
    for (std::size_t i = 0U; i < blob.size(); ++i) {
        blob[i] = static_cast<std::uint8_t>((i * 37U + 11U) & 0xFFU);
    }
    std::vector<AssetChunk> chunks;
    const auto manifest = ChunkedAssetTransfer::split_blob("mesh_hero_01", blob, 1024U, chunks);
    REQUIRE(manifest.ok());
    CHECK(chunks.size() == 3U);

    ChunkedAssetTransfer recv;
    recv.begin_receive(manifest.value());
    REQUIRE(recv.receive_chunk(chunks[2]).ok());
    REQUIRE(recv.receive_chunk(chunks[0]).ok());
    REQUIRE(recv.receive_chunk(chunks[1]).ok());
    CHECK(recv.is_complete());
    const auto reassembled = recv.finalize();
    REQUIRE(reassembled.ok());
    CHECK(reassembled.value() == blob);

    IpApprovalGate gate;
    IpApprovalRecord rec;
    rec.asset_id = "genai_tex_01";
    rec.generator_model = "clean-model-v1";
    rec.license_class = "commercial-cleared";
    gate.submit_for_review(rec);
    CHECK_FALSE(gate.is_approved_for_shipping("genai_tex_01"));
    CHECK_FALSE(
        gate.decide("genai_tex_01", artist, IpApprovalStatus::Approved, "nope", 1600U).ok());

    OidcIdentity legal = artist;
    legal.subject = "legal-reviewer";
    legal.role = TeamRole::Approver;
    REQUIRE(gate.decide("genai_tex_01", legal, IpApprovalStatus::Approved, "cleared", 1601U).ok());
    CHECK(gate.is_approved_for_shipping("genai_tex_01"));
}

TEST_CASE("Importer translates shader graphs and script/blueprint structures with diagnostics") {
    const std::vector<ExternalShaderNode> unity_nodes{
        {"n1", "SampleTexture2DNode", {}},
        {"n2", "MultiplyNode", {"n1"}},
        {"n3", "CustomVendorNode", {"n2"}},
        {"n4", "PBRMasterNode", {"n3"}},
    };
    const ShaderGraphConversionResult sg =
        translate_shader_graph(SourceEngineKind::Unity, unity_nodes);
    CHECK(sg.mapped_count == 3U);
    CHECK(sg.fallback_count == 1U);
    CHECK(sg.diagnostics.size() == 1U);
    REQUIRE(sg.nodes.size() == 4U);
    CHECK(sg.nodes[0].slash_op == "texture_sample");
    CHECK(sg.nodes[2].slash_op == "passthrough");

    const ScriptTranslationResult cs = translate_script_unit(
        SourceEngineKind::Unity, "void Update() {\n  float x = Input.GetAxis(\"H\") * "
                                 "Time.deltaTime;\n  StartCoroutine(Foo());\n}\n");
    CHECK(cs.replaced_symbols == 3U);
    CHECK(cs.translated_source.find("on_tick(float dt)") != std::string::npos);
    CHECK(cs.diagnostics.size() == 1U);

    const ScriptTranslationResult bp = translate_script_unit(
        SourceEngineKind::Unreal, "EventTick -> GetActorLocation -> PrintString");
    CHECK(bp.replaced_symbols == 3U);
    CHECK(bp.translated_source.find("on_tick") != std::string::npos);
}

}
