#include "slash/xr/advanced.hpp"

#include <doctest/doctest.h>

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

    const VrsFoveationMap vrs = build_vrs_foveation_map(16U, 16U, {0.5F, 0.5F}, 0.2F, 0.45F);
    REQUIRE(vrs.rates.size() == 256U);
    CHECK(vrs.rates[8U * 16U + 8U] == VrsShadingRate::Rate1x1);
    CHECK(vrs.rates[0U] == VrsShadingRate::Rate4x4);

    VisionOsTargetDescriptor bad_vos;
    bad_vos.bundle_identifier = "invalid";
    CHECK_FALSE(validate_visionos_target(bad_vos).ok());

    VisionOsTargetDescriptor ok_vos;
    ok_vos.bundle_identifier = "com.slashengine.demo";
    CHECK(validate_visionos_target(ok_vos).ok());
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

    ConsoleSdkPluginManifest bad_nda = m;
    bad_nda.bundles_proprietary_headers = true;
    CHECK_FALSE(validate_console_sdk_manifest(bad_nda).ok());

    ConsoleSdkPluginManifest bad_hash = m;
    bad_hash.archive_sha256 = "not-a-sha256";
    CHECK_FALSE(validate_console_sdk_manifest(bad_hash).ok());

    ConsoleSdkPluginManifest bad_url = m;
    bad_url.fetcher_url = "http://insecure.example/sdk.tar";
    CHECK_FALSE(validate_console_sdk_manifest(bad_url).ok());
}

}
