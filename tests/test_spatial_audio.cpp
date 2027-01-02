#include "slash/audio/spatial.hpp"

#include <doctest/doctest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using namespace slash;
using namespace slash::audio;

TEST_CASE("HRTF spatializer produces symmetric center cues and directional ITD/ILD") {
    ListenerPose listener;
    listener.position = {0.0F, 0.0F, 0.0F};
    listener.forward = {0.0F, 0.0F, -1.0F};
    listener.up = {0.0F, 1.0F, 0.0F};

    const HrtfConfig cfg{.head_radius_m = 0.0875F,
                         .speed_of_sound_mps = 343.0F,
                         .sample_rate = 48000U,
                         .min_distance = 0.5F,
                         .max_distance = 50.0F,
                         .rolloff_factor = 1.0F};

    const HrtfParameters center = compute_hrtf_parameters(listener, {0.0F, 0.0F, -2.0F}, cfg);
    CHECK(center.left_gain == doctest::Approx(center.right_gain));
    CHECK(center.left_delay_samples == doctest::Approx(0.0F));
    CHECK(center.right_delay_samples == doctest::Approx(0.0F));

    const HrtfParameters right_src = compute_hrtf_parameters(listener, {2.0F, 0.0F, 0.0F}, cfg);
    CHECK(right_src.right_gain > right_src.left_gain);
    CHECK(right_src.left_delay_samples > 20.0F);
    CHECK(right_src.right_delay_samples == doctest::Approx(0.0F));
    CHECK(right_src.left_lpf_hz < right_src.right_lpf_hz);

    const HrtfParameters left_src = compute_hrtf_parameters(listener, {-2.0F, 0.0F, 0.0F}, cfg);
    CHECK(left_src.left_gain == doctest::Approx(right_src.right_gain));
    CHECK(left_src.right_gain == doctest::Approx(right_src.left_gain));
    CHECK(left_src.right_delay_samples == doctest::Approx(right_src.left_delay_samples));

    HrtfSpatializer spat(cfg);
    std::vector<float> mono(256U, 0.0F);
    mono[0] = 1.0F;
    std::vector<float> stereo(512U, 0.0F);
    spat.process_mono_to_stereo(mono.data(), stereo.data(), mono.size(), listener,
                                {2.0F, 0.0F, 0.0F});
    float energy_l = 0.0F;
    float energy_r = 0.0F;
    for (std::size_t i = 0U; i < mono.size(); ++i) {
        energy_l += stereo[2U * i] * stereo[2U * i];
        energy_r += stereo[2U * i + 1U] * stereo[2U * i + 1U];
    }
    CHECK(energy_r > energy_l * 2.0F);
}

TEST_CASE("AcousticScene computes direct occlusion and routes around walls via open portals") {
    AcousticScene scene;
    AcousticOccluder wall;
    wall.id = 1U;
    wall.min_bounds = {-2.0F, -2.0F, -0.25F};
    wall.max_bounds = {2.0F, 2.0F, 0.25F};
    wall.material = {.transmission_gain = 0.1F, .low_pass_hz = 800.0F, .absorption = 0.8F};
    scene.upsert_occluder(wall);

    const AcousticOcclusionResult clear = scene.query({0.0F, 0.0F, 2.0F}, {1.0F, 0.0F, 2.0F});
    CHECK(clear.hit_count == 0U);
    CHECK(clear.direct_gain == doctest::Approx(1.0F));
    CHECK(clear.occlusion == doctest::Approx(0.0F));

    const AcousticOcclusionResult blocked = scene.query({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, -2.0F});
    CHECK(blocked.hit_count == 1U);
    CHECK(blocked.direct_gain == doctest::Approx(0.1F));
    CHECK(blocked.low_pass_hz == doctest::Approx(800.0F));
    CHECK(blocked.occlusion == doctest::Approx(0.9F));

    AcousticPortal door;
    door.id = 7U;
    door.center = {3.0F, 0.0F, 0.0F};
    door.openness = 1.0F;
    scene.upsert_portal(door);

    const AcousticOcclusionResult via_door = scene.query({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, -2.0F});
    CHECK(via_door.via_portal_id == 7U);
    CHECK(via_door.direct_gain > blocked.direct_gain);
    CHECK(via_door.low_pass_hz > blocked.low_pass_hz);
    CHECK(via_door.effective_source_position.x == doctest::Approx(3.0F));

    REQUIRE(scene.set_portal_openness(7U, 0.0F));
    const AcousticOcclusionResult closed = scene.query({0.0F, 0.0F, 2.0F}, {0.0F, 0.0F, -2.0F});
    CHECK(closed.via_portal_id == 0U);
    CHECK(closed.direct_gain == doctest::Approx(0.1F));
}

TEST_CASE("PartitionedConvolver reproduces multi-partition impulse responses deterministically") {
    std::vector<float> ir(160U, 0.0F);
    ir[0] = 0.5F;
    ir[10] = 0.25F;
    ir[140] = 0.125F;

    PartitionedConvolver conv;
    CHECK_FALSE(conv.load_impulse_response({}, 64U).ok());
    CHECK_FALSE(conv.load_impulse_response(ir, 50U).ok());
    REQUIRE(conv.load_impulse_response(ir, 64U).ok());
    CHECK(conv.partition_count() == 3U);

    std::vector<float> in(320U, 0.0F);
    in[0] = 1.0F;
    std::vector<float> out(320U, 0.0F);
    conv.process(in.data(), out.data(), in.size(), 1.0F, 0.0F);

    CHECK(out[63] == doctest::Approx(0.5F).epsilon(1e-4F));
    CHECK(out[73] == doctest::Approx(0.25F).epsilon(1e-4F));
    CHECK(out[203] == doctest::Approx(0.125F).epsilon(1e-4F));

    PartitionedConvolver conv2;
    REQUIRE(conv2.load_impulse_response(ir, 64U).ok());
    std::vector<float> out2(320U, 0.0F);
    conv2.process(in.data(), out2.data(), in.size(), 1.0F, 0.0F);
    for (std::size_t i = 0U; i < out.size(); ++i) {
        CHECK(out[i] == doctest::Approx(out2[i]).epsilon(1e-6F));
    }
}

TEST_CASE("VoicePriorityPool steals/virtualizes voices and advances virtual playback clocks") {
    VoicePriorityPool pool(2U);
    REQUIRE(pool.add_voice({.id = 1U, .priority = 200U, .linear_gain = 1.0F, .distance = 1.0F}));
    REQUIRE(pool.add_voice({.id = 2U, .priority = 150U, .linear_gain = 1.0F, .distance = 2.0F}));
    REQUIRE(pool.add_voice({.id = 3U,
                            .priority = 50U,
                            .linear_gain = 0.5F,
                            .distance = 20.0F,
                            .duration_sec = 10.0F,
                            .looping = true,
                            .steal_policy = VoiceStealPolicy::Virtualize}));
    REQUIRE(pool.add_voice({.id = 4U,
                            .priority = 10U,
                            .linear_gain = 0.2F,
                            .distance = 40.0F,
                            .steal_policy = VoiceStealPolicy::Kill}));

    const VoicePoolStats s1 = pool.update(0.5F);
    CHECK(s1.active_count == 2U);
    CHECK(s1.virtual_count == 1U);
    CHECK(s1.stolen_count == 1U);
    REQUIRE(pool.find_voice(3U) != nullptr);
    CHECK(pool.find_voice(3U)->state == VoiceState::Virtual);
    CHECK(pool.find_voice(3U)->playback_time_sec == doctest::Approx(0.5F));

    REQUIRE(pool.update_voice_metrics(3U, 2.0F, 0.5F, 250U));
    const VoicePoolStats s2 = pool.update(0.5F);
    CHECK(s2.promoted_count == 1U);
    CHECK(s2.demoted_count == 1U);
    CHECK(pool.find_voice(3U)->state == VoiceState::Active);
    CHECK(pool.find_voice(3U)->playback_time_sec == doctest::Approx(1.0F));
}

TEST_CASE("RtpcSystem smoothly slews parameters and maps piecewise curves") {
    RtpcSystem rtpc;
    rtpc.define_parameter("engine_rpm", 1000.0F, 500.0F, 8000.0F, 2000.0F);
    rtpc.add_binding({.parameter_name = "engine_rpm",
                      .target_property = "pitch_semitones",
                      .points = {{1000.0F, 0.0F}, {5000.0F, 12.0F}, {8000.0F, 18.0F}}});

    REQUIRE(rtpc.set_target("engine_rpm", 5000.0F));
    CHECK(rtpc.current_value("engine_rpm") == doctest::Approx(1000.0F));

    rtpc.step(1.0F);
    CHECK(rtpc.current_value("engine_rpm") == doctest::Approx(3000.0F));
    CHECK(rtpc.evaluate_property("pitch_semitones") == doctest::Approx(6.0F));

    rtpc.step(2.0F);
    CHECK(rtpc.current_value("engine_rpm") == doctest::Approx(5000.0F));
    CHECK(rtpc.evaluate_property("pitch_semitones") == doctest::Approx(12.0F));
}

}
