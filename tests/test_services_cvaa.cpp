#include "slash/accessibility/cvaa.hpp"
#include "slash/services/liveops.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <limits>
#include <string>

namespace {

using namespace slash;
using namespace slash::accessibility;
using namespace slash::services;

std::string base64url_encode(std::string_view input) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::uint32_t acc = 0U;
    int bits = 0;
    for (const char ch : input) {
        const auto c = static_cast<unsigned char>(ch);
        acc = (acc << 8U) | c;
        bits += 8;
        while (bits >= 6) {
            bits -= 6;
            out.push_back(kAlphabet[(acc >> static_cast<unsigned>(bits)) & 0x3FU]);
        }
    }
    if (bits > 0) {
        out.push_back(kAlphabet[(acc << static_cast<unsigned>(6 - bits)) & 0x3FU]);
    }
    return out;
}

TEST_CASE("CVAA captions, Daltonization colorblind filter, TTS narration, and hold-to-toggle") {
    ClosedCaptionQueue captions;
    CaptionStyle style;
    style.max_visible_lines = 2U;
    captions.set_style(style);

    captions.push("NPC", "Ambient wind", 3.0F, CaptionPriority::Ambient);
    captions.push("Guide", "Look right!", 4.0F, CaptionPriority::Dialogue, 1.2F);
    captions.push("Alert", "Incoming!", 2.0F, CaptionPriority::Critical, -1.2F);

    const auto visible = captions.visible_entries();
    REQUIRE(visible.size() == 2U);
    CHECK(visible[0].priority == CaptionPriority::Critical);
    CHECK(captions.format_entry(visible[0]) == "[<] Alert: Incoming!");
    CHECK(captions.format_entry(visible[1]) == "[>] Guide: Look right!");

    captions.step(2.5F);
    CHECK(captions.active_count() == 2U);

    ColorFilterSettings protan;
    protan.mode = ColorblindMode::Protanopia;
    protan.strength = 1.0F;
    protan.high_contrast = false;
    const Vec3 red_in{0.9F, 0.1F, 0.1F};
    const Vec3 red_out = apply_daltonization(red_in, protan);
    CHECK(red_out.z > red_in.z);

    std::array<std::uint8_t, 4> px{230U, 30U, 30U, 255U};
    apply_daltonization_rgba8(px.data(), 1U, protan);
    CHECK(px[2] > 30U);
    CHECK(px[3] == 255U);

    TtsNarrationQueue tts;
    CHECK(tts.enqueue("ignored while disabled") == 0U);
    tts.set_enabled(true);
    tts.set_speech_rate(1.5F);
    REQUIRE(tts.enqueue("Low line", "en-US", TtsPriority::Low) != 0U);
    REQUIRE(tts.enqueue("Normal line", "en-US", TtsPriority::Normal) != 0U);
    CHECK(tts.pop_next()->text == "Normal line");
    REQUIRE(tts.enqueue("Urgent alert", "en-US", TtsPriority::Interrupt) != 0U);
    CHECK(tts.pending_count() == 1U);
    const auto next = tts.pop_next();
    REQUIRE(next.has_value());
    CHECK(next->text == "Urgent alert");
    CHECK(next->rate == doctest::Approx(1.5F));

    HoldToToggleAdapter toggle(HoldBehavior::Toggle);
    CHECK(toggle.update(true, 0.016F, 0.2F));
    CHECK(toggle.update(false, 0.05F, 0.2F));
    CHECK(toggle.update(true, 0.05F, 0.2F));
    CHECK(toggle.update(false, 0.2F, 0.2F));
    CHECK_FALSE(toggle.update(true, 0.05F, 0.2F));

    CvaaAccessibilityProfile bad;
    bad.motor.game_speed_scale = std::numeric_limits<float>::quiet_NaN();
    bad.tts_rate = std::numeric_limits<float>::infinity();
    const CvaaAccessibilityProfile safe = sanitize_profile(bad);
    CHECK(safe.motor.game_speed_scale == doctest::Approx(1.0F));
    CHECK(safe.tts_rate == doctest::Approx(2.5F));
}

TEST_CASE("LiveOps StoreKit 2 JWS structural parsing, cloud save conflicts, matchmaking, and crash "
          "envelopes") {
    const std::string hdr = base64url_encode(R"({"alg":"ES256","x5c":["cert"]})");
    const std::string payload = base64url_encode(
        R"({"transactionId":"1001","originalTransactionId":"1000","productId":"pro_pack","bundleId":"com.game.app","environment":"Production","purchaseDate":1700000000000,"revocationDate":null})");
    const std::string sig = base64url_encode(std::string(64U, 'S'));
    const std::string jws = hdr + "." + payload + "." + sig;

    const auto tx = parse_storekit2_jws_payload(jws, "com.game.app");
    REQUIRE(tx.ok());
    CHECK(tx.value().transaction_id == "1001");
    CHECK(tx.value().product_id == "pro_pack");
    CHECK_FALSE(tx.value().revoked);
    CHECK_FALSE(parse_storekit2_jws_payload(jws, "com.other.app").ok());
    CHECK_FALSE(parse_storekit2_jws_payload(jws, "").ok());
    CHECK_FALSE(parse_storekit2_jws_payload(jws + "=garbage", "com.game.app").ok());

    CloudSaveSlot local;
    local.slot_id = "slot1";
    local.revision = 4U;
    local.modified_epoch_ms = 1000U;
    local.payload = "local-data";
    CloudSaveSlot remote;
    remote.slot_id = "slot1";
    remote.revision = 5U;
    remote.modified_epoch_ms = 2000U;
    remote.payload = "remote-data";
    const CloudSyncDecision newest =
        resolve_cloud_save_conflict(local, remote, CloudConflictPolicy::PreferNewestTimestamp);
    CHECK(newest.action == CloudSyncDecision::Action::UseRemote);
    CHECK(newest.resolved.payload == "remote-data");

    CloudSaveSlot tie_remote = local;
    tie_remote.payload = "diverged-data";
    const CloudSyncDecision tie =
        resolve_cloud_save_conflict(local, tie_remote, CloudConflictPolicy::PreferNewestTimestamp);
    CHECK(tie.action == CloudSyncDecision::Action::ConflictPending);

    const CloudSyncDecision manual =
        resolve_cloud_save_conflict(local, remote, CloudConflictPolicy::ManualMerge);
    CHECK(manual.action == CloudSyncDecision::Action::ConflictPending);

    MatchmakingService mm;
    MatchmakingCriteria c1;
    c1.region = "us-west";
    c1.game_mode = "ranked";
    c1.max_players = 2U;
    MatchmakingCriteria c2 = c1;
    c2.max_players = 4U;
    const auto l1 = mm.create_lobby("host-1", c1, 1200);
    const auto l2 = mm.create_lobby("host-2", c2, 1800);
    REQUIRE(l1.ok());
    REQUIRE(l2.ok());

    MatchmakingCriteria search;
    search.region = "us-west";
    search.game_mode = "ranked";
    search.min_skill = 1000;
    search.max_skill = 2000;
    const auto matches = mm.find_matches(search, 1250);
    REQUIRE(matches.size() == 2U);
    CHECK(matches[0].lobby_id == l1.value().lobby_id);

    REQUIRE(mm.join_lobby(l1.value().lobby_id, "p2").ok());
    CHECK_FALSE(mm.join_lobby(l1.value().lobby_id, "p3").ok());
    CHECK(mm.leave_lobby(l1.value().lobby_id, "host-1"));
    const auto migrated = mm.find_lobby(l1.value().lobby_id);
    REQUIRE(migrated.has_value());
    CHECK(migrated->host_player_id == "p2");

    CrashTransportConfig cfg;
    cfg.dsn_url = "https://";
    cfg.release_version = "1.0.0";
    cfg.user_consent_granted = true;
    CHECK_FALSE(build_crash_envelope(cfg, "macos", "build-1", "MDMP_BYTES").ok());

    cfg.dsn_url = "https://ingest.example.invalid/123";
    cfg.user_consent_granted = false;
    CHECK_FALSE(build_crash_envelope(cfg, "macos", "build-1", "MDMP_BYTES").ok());
    cfg.user_consent_granted = true;
    const auto env =
        build_crash_envelope(cfg, "macos", "build-1", "MDMP_BYTES",
                             {{"gpu", "m5"}, {"user", "player@example.invalid"}}, 1700000000ULL);
    REQUIRE(env.ok());
    CHECK(env.value().tags.at("user") == "[redacted]");
    const json::Value env_json = crash_envelope_to_json(env.value());
    REQUIRE(env_json.find("event_id") != nullptr);
    CHECK(env_json.find("event_id")->as_string().size() == 32U);
}

}
