#include "slash/xr/advanced.hpp"

#include <doctest/doctest.h>

#include <limits>
#include <string>

namespace {

using namespace slash::xr;

TEST_CASE("OpenXR hand tracking, VRS foveation map, and visionOS target validation") {
    HandTrackingState hand;
    hand.side = HandSide::Right;
    hand.active = true;
    hand.joints[5].valid = true;
    hand.joints[5].position = {0.0F, 0.0F, 0.0F};
    hand.joints[10].valid = true;
    hand.joints[10].position = {0.01F, 0.0F, 0.0F};
    CHECK(compute_hand_pinch_strength(hand, 0.04F) == doctest::Approx(0.75F).epsilon(0.01));

    hand.joints[10].position = {0.10F, 0.0F, 0.0F};
    CHECK(compute_hand_pinch_strength(hand, 0.04F) == doctest::Approx(0.0F));

    HandTrackingState inactive = hand;
    inactive.active = false;
    inactive.joints[10].position = {0.0F, 0.0F, 0.0F};
    CHECK(compute_hand_pinch_strength(inactive, 0.04F) == doctest::Approx(0.0F));

    HandTrackingState invalid_joint = hand;
    invalid_joint.joints[5].valid = false;
    CHECK(compute_hand_pinch_strength(invalid_joint, 0.04F) == doctest::Approx(0.0F));

    HandTrackingState nan_hand = hand;
    nan_hand.joints[10].position.x = std::numeric_limits<float>::quiet_NaN();
    CHECK(compute_hand_pinch_strength(nan_hand, 0.04F) == doctest::Approx(0.0F));

    hand.joints[10].position = {0.01F, 0.0F, 0.0F};
    CHECK(compute_hand_pinch_strength(hand, -1.0F) == doctest::Approx(0.75F).epsilon(0.01));

    const VrsFoveationMap vrs = build_vrs_foveation_map(16U, 16U, {0.5F, 0.5F}, 0.2F, 0.45F);
    REQUIRE(vrs.rates.size() == 256U);
    CHECK(vrs.rates[8U * 16U + 8U] == VrsShadingRate::Rate1x1);
    CHECK(vrs.rates[8U * 16U + 12U] == VrsShadingRate::Rate2x2);
    CHECK(vrs.rates[0U] == VrsShadingRate::Rate4x4);

    const VrsFoveationMap zero_rad = build_vrs_foveation_map(4U, 4U, {0.5F, 0.5F}, 0.0F, 0.0F);
    REQUIRE(zero_rad.rates.size() == 16U);
    CHECK(zero_rad.rates[0U] == VrsShadingRate::Rate4x4);
    CHECK(zero_rad.rates[5U] == VrsShadingRate::Rate4x4);

    const VrsFoveationMap clamped = build_vrs_foveation_map(
        0U, 999U, {std::numeric_limits<float>::quiet_NaN(), 2.0F}, 0.4F, 0.1F);
    CHECK(clamped.tiles_x == 1U);
    CHECK(clamped.tiles_y == 256U);
    CHECK(clamped.rates.size() == 256U);

    VisionOsTargetDescriptor ok_vos;
    ok_vos.bundle_identifier = "com.slashengine.demo";
    ok_vos.minimum_visionos = "2.1";
    CHECK(validate_visionos_target(ok_vos).ok());

    for (const char* bad_id :
         {"", "invalid", ".", "..", ".foo", "foo.", "com..app", "com.bad id"}) {
        VisionOsTargetDescriptor bad_vos = ok_vos;
        bad_vos.bundle_identifier = bad_id;
        CHECK_FALSE(validate_visionos_target(bad_vos).ok());
    }
    for (const char* bad_ver : {"", "abc", "0.0", "-1.0", "2..0", "2.0 "}) {
        VisionOsTargetDescriptor bad_vos = ok_vos;
        bad_vos.minimum_visionos = bad_ver;
        CHECK_FALSE(validate_visionos_target(bad_vos).ok());
    }
}

TEST_CASE("NDA-compliant console SDK plugin manifest rejects proprietary bundling and validates "
          "hashes") {
    ConsoleSdkPluginManifest m;
    m.platform = ConsolePlatformKind::Ps5;
    m.plugin_name = "slash-ps5-sdk-adapter";
    m.vendor_sdk_min_version = "10.00";
    m.fetcher_url = "https://partners.vendor.example/sdk/ps5-adapter.tar.zst";
    m.archive_sha256 = std::string(64U, 'a');
    m.requires_nda_devkit = true;
    m.bundles_proprietary_headers = false;
    CHECK(validate_console_sdk_manifest(m).ok());

    ConsoleSdkPluginManifest bad_plat = m;
    bad_plat.platform = static_cast<ConsolePlatformKind>(99U);
    CHECK_FALSE(validate_console_sdk_manifest(bad_plat).ok());

    ConsoleSdkPluginManifest bad_abi = m;
    bad_abi.abi_version = kConsolePluginAbiVersion + 1U;
    CHECK_FALSE(validate_console_sdk_manifest(bad_abi).ok());

    ConsoleSdkPluginManifest bad_nda = m;
    bad_nda.bundles_proprietary_headers = true;
    CHECK_FALSE(validate_console_sdk_manifest(bad_nda).ok());

    ConsoleSdkPluginManifest no_devkit = m;
    no_devkit.requires_nda_devkit = false;
    CHECK_FALSE(validate_console_sdk_manifest(no_devkit).ok());

    for (const char* bad_name : {"", "   ", "../escape", "a/b", "-bad"}) {
        ConsoleSdkPluginManifest bad = m;
        bad.plugin_name = bad_name;
        CHECK_FALSE(validate_console_sdk_manifest(bad).ok());
    }

    for (const char* bad_ver : {"", "v10", "0.0", "10..0"}) {
        ConsoleSdkPluginManifest bad = m;
        bad.vendor_sdk_min_version = bad_ver;
        CHECK_FALSE(validate_console_sdk_manifest(bad).ok());
    }

    for (const char* bad_url : {"http://insecure.example/sdk.tar", "https://", "https:///path",
                                "https://user:pass@vendor.example/sdk.tar",
                                "https://vendor.example/sdk with spaces.tar"}) {
        ConsoleSdkPluginManifest bad = m;
        bad.fetcher_url = bad_url;
        CHECK_FALSE(validate_console_sdk_manifest(bad).ok());
    }

    ConsoleSdkPluginManifest bad_hash = m;
    bad_hash.archive_sha256 = "not-a-sha256";
    CHECK_FALSE(validate_console_sdk_manifest(bad_hash).ok());
}

}
