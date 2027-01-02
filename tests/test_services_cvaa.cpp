#include "slash/accessibility/cvaa.hpp"
#include "slash/services/liveops.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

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
    for (const unsigned char c : input) {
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

    const ColorFilterSettings protan{
        .mode = ColorblindMode::Protanopia, .strength = 1.0F, .high_contrast = false};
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
    REQUIRE(tts.enqueue("First line", "en-US", TtsPriority::Normal) != 0U);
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
    bad.motor.game_speed_scale = 0.01F;
    bad.tts_rate = 99.0F;
    const CvaaAccessibilityProfile safe = sanitize_profile(bad);
    CHECK(safe.motor.game_speed_scale == doctest::Approx(0.25F));
    CHECK(safe.tts_rate == doctest::Approx(2.5F));
}

TEST_CASE("LiveOps StoreKit 2 JWS validation, cloud save conflicts, matchmaking, and crash "
          "envelopes") {
    const std::string hdr = base64url_encode(R"({"alg":"ES256","x5c":["cert"]})");
    const std::string payload = base64url_encode(
        R"({"transactionId":"1001","originalTransactionId":"1000","productId":"pro_pack","bundleId":"com.game.app","environment":"Production","purchaseDate":1700000000000})");
    const std::string sig = base64url_encode(std::string(64U, 'S'));
    const std::string jws = hdr + "." + payload + "." + sig;

    const auto tx = verify_storekit2_jws_payload(jws, "com.game.app");
    REQUIRE(tx.ok());
    CHECK(tx.value().transaction_id == "1001");
    CHECK(tx.value().product_id == "pro_pack");
    CHECK_FALSE(tx.value().revoked);
    CHECK_FALSE(verify_storekit2_jws_payload(jws, "com.other.app").ok());

    const CloudSaveSlot local{
        .slot_id = "slot1", .revision = 4U, .modified_epoch_ms = 1000U, .payload = "local-data"};
    const CloudSaveSlot remote{
        .slot_id = "slot1", .revision = 5U, .modified_epoch_ms = 2000U, .payload = "remote-data"};
    const CloudSyncDecision newest =
        resolve_cloud_save_conflict(local, remote, CloudConflictPolicy::PreferNewestTimestamp);
    CHECK(newest.action == CloudSyncDecision::Action::UseRemote);
    CHECK(newest.resolved.payload == "remote-data");

    const CloudSyncDecision manual =
        resolve_cloud_save_conflict(local, remote, CloudConflictPolicy::ManualMerge);
    CHECK(manual.action == CloudSyncDecision::Action::ConflictPending);

    MatchmakingService mm;
    const auto l1 = mm.create_lobby(
        "host-1", {.region = "us-west", .game_mode = "ranked", .max_players = 2U}, 1200);
    const auto l2 = mm.create_lobby(
        "host-2", {.region = "us-west", .game_mode = "ranked", .max_players = 4U}, 1800);
    REQUIRE(l1.ok());
    REQUIRE(l2.ok());

    const auto matches = mm.find_matches(
        {.region = "us-west", .game_mode = "ranked", .min_skill = 1000, .max_skill = 2000}, 1250);
    REQUIRE(matches.size() == 2U);
    CHECK(matches[0].lobby_id == l1.value().lobby_id);

    REQUIRE(mm.join_lobby(l1.value().lobby_id, "p2").ok());
    CHECK_FALSE(mm.join_lobby(l1.value().lobby_id, "p3").ok());
    CHECK(mm.leave_lobby(l1.value().lobby_id, "host-1"));
    const auto migrated = mm.find_lobby(l1.value().lobby_id);
    REQUIRE(migrated.has_value());
    CHECK(migrated->host_player_id == "p2");

    CrashTransportConfig cfg;
    cfg.dsn_url = "https://ingest.example.invalid/123";
    cfg.release_version = "1.0.0";
    cfg.user_consent_granted = false;
    CHECK_FALSE(build_crash_envelope(cfg, "macos", "build-1", "MDMP_BYTES").ok());
    cfg.user_consent_granted = true;
    const auto env =
        build_crash_envelope(cfg, "macos", "build-1", "MDMP_BYTES", {{"gpu", "m5"}}, 1700000000ULL);
    REQUIRE(env.ok());
    const json::Value env_json = crash_envelope_to_json(env.value());
    REQUIRE(env_json.find("event_id") != nullptr);
    CHECK(env_json.find("event_id")->as_string().size() == 32U);
}

}
