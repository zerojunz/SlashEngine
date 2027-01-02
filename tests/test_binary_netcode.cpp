#include "slash/net/binary_protocol.hpp"
#include "slash/net/enet.hpp"
#include "slash/net/replication.hpp"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace {

using namespace slash;
using namespace slash::net;

TEST_CASE("BitWriter and BitReader round-trip bitfields, varints, quantized floats, and smallest-"
          "three quaternions") {
    BitWriter writer;
    writer.write_bool(true);
    writer.write_bits(0x2AU, 6);
    writer.write_varuint(300000ULL);
    writer.write_varint(-123456);
    writer.write_quantized_float(12.345F, -100.0F, 100.0F, 16);
    writer.write_vec3_quantized({-12.5F, 3.25F, 99.5F}, {-100.0F, -100.0F, -100.0F},
                                {100.0F, 100.0F, 100.0F}, 16);
    const std::array<float, 4> q_in{0.0F, 0.70710678F, 0.0F, 0.70710678F};
    writer.write_smallest_three_quat(q_in, 12);
    writer.write_string("hello-binary");

    const std::vector<std::uint8_t> bytes = writer.take_bytes();
    CHECK(bytes.size() < 40U);

    BitReader reader(bytes);
    auto b = reader.read_bool();
    REQUIRE(b.ok());
    CHECK(b.value());
    auto bits = reader.read_bits(6);
    REQUIRE(bits.ok());
    CHECK(bits.value() == 0x2AU);
    auto vu = reader.read_varuint();
    REQUIRE(vu.ok());
    CHECK(vu.value() == 300000ULL);
    auto vi = reader.read_varint();
    REQUIRE(vi.ok());
    CHECK(vi.value() == -123456);
    auto qf = reader.read_quantized_float(-100.0F, 100.0F, 16);
    REQUIRE(qf.ok());
    CHECK(qf.value() == doctest::Approx(12.345F).epsilon(0.01));
    auto qv = reader.read_vec3_quantized({-100.0F, -100.0F, -100.0F}, {100.0F, 100.0F, 100.0F}, 16);
    REQUIRE(qv.ok());
    CHECK(qv.value().x == doctest::Approx(-12.5F).epsilon(0.01));
    CHECK(qv.value().y == doctest::Approx(3.25F).epsilon(0.01));
    CHECK(qv.value().z == doctest::Approx(99.5F).epsilon(0.01));
    auto qr = reader.read_smallest_three_quat(12);
    REQUIRE(qr.ok());
    const float dot = std::abs(qr.value()[0] * q_in[0] + qr.value()[1] * q_in[1] +
                               qr.value()[2] * q_in[2] + qr.value()[3] * q_in[3]);
    CHECK(dot > 0.9995F);
    auto str = reader.read_string();
    REQUIRE(str.ok());
    CHECK(str.value() == "hello-binary");

    CHECK_FALSE(reader.read_bits(1).ok());
}

TEST_CASE("SnapshotDeltaCodec compresses unchanged entities and tracks acked baselines") {
    WorldSnapshot snap1;
    snap1.tick = 10U;
    for (std::uint32_t i = 1U; i <= 32U; ++i) {
        NetEntityState st;
        st.entity_id = i;
        st.position = {static_cast<float>(i) * 2.0F, 1.0F, -static_cast<float>(i)};
        st.velocity = {0.5F, 0.0F, -0.25F};
        st.flags = i & 3U;
        st.scalars[1U] = 100.0F;
        snap1.entities.emplace(i, st);
    }

    auto full_bytes = SnapshotDeltaCodec::encode_delta(nullptr, snap1);
    REQUIRE(full_bytes.ok());
    auto decoded1 = SnapshotDeltaCodec::decode_delta(nullptr, full_bytes.value());
    REQUIRE(decoded1.ok());
    CHECK(decoded1.value().tick == 10U);
    CHECK(decoded1.value().entities.size() == 32U);

    AckSnapshotWindow window(16U);
    window.record_sent(decoded1.value());
    CHECK(window.acknowledged_baseline() == nullptr);
    REQUIRE(window.acknowledge(10U));
    REQUIRE(window.acknowledged_baseline() != nullptr);

    WorldSnapshot snap2 = decoded1.value();
    snap2.tick = 11U;
    snap2.entities[1U].position.x += 1.5F;
    snap2.entities[1U].scalars[1U] = 85.0F;
    snap2.entities.erase(32U);

    auto delta_bytes = SnapshotDeltaCodec::encode_delta(window.acknowledged_baseline(), snap2);
    REQUIRE(delta_bytes.ok());
    CHECK(delta_bytes.value().size() * 4U < full_bytes.value().size());

    auto decoded2 =
        SnapshotDeltaCodec::decode_delta(window.acknowledged_baseline(), delta_bytes.value());
    REQUIRE(decoded2.ok());
    CHECK(decoded2.value().tick == 11U);
    CHECK(decoded2.value().entities.size() == 31U);
    CHECK_FALSE(decoded2.value().entities.contains(32U));
    CHECK(decoded2.value().entities[1U].position.x ==
          doctest::Approx(snap2.entities[1U].position.x).epsilon(0.05));
    CHECK(decoded2.value().entities[1U].scalars[1U] == doctest::Approx(85.0F).epsilon(0.5));

    WorldSnapshot wrong_base = snap2;
    wrong_base.tick = 99U;
    CHECK_FALSE(SnapshotDeltaCodec::decode_delta(&wrong_base, delta_bytes.value()).ok());
}

TEST_CASE("Spatial interest, bandwidth budgeting, lag compensation, interpolation, prediction, "
          "IPv6 endpoints, and batched ENet flush") {
    SpatialInterestGrid grid(16.0F);
    grid.upsert_entity(1U, {0.0F, 0.0F, 0.0F});
    grid.upsert_entity(2U, {10.0F, 0.0F, 0.0F});
    grid.upsert_entity(3U, {500.0F, 0.0F, 0.0F});
    grid.upsert_entity(4U, {900.0F, 0.0F, 0.0F}, true);
    grid.set_peer_view(10, {0.0F, 0.0F, 0.0F}, 25.0F);
    const std::vector<std::uint32_t> rel = grid.relevant_entities(10);
    CHECK(rel == std::vector<std::uint32_t>{1U, 2U, 4U});

    BandwidthBudgeter budgeter;
    budgeter.set_peer_budget(10, 64U);
    budgeter.mark_dirty(10, 1U, 10.0F, 40U);
    budgeter.mark_dirty(10, 2U, 1.0F, 40U);
    const auto tick1 = budgeter.select_for_tick(10);
    REQUIRE(tick1 == std::vector<std::uint32_t>{1U});
    const auto tick2 = budgeter.select_for_tick(10);
    REQUIRE(tick2 == std::vector<std::uint32_t>{2U});

    LagCompensationHistory history(32U);
    std::map<std::uint32_t, NetEntityState> f0;
    f0[1U].entity_id = 1U;
    f0[1U].position = {0.0F, 0.0F, 0.0F};
    std::map<std::uint32_t, NetEntityState> f1;
    f1[1U].entity_id = 1U;
    f1[1U].position = {10.0F, 0.0F, 0.0F};
    history.record(1.0, f0);
    history.record(2.0, f1);
    const auto rewound = history.sample_at(1.25);
    REQUIRE(rewound.contains(1U));
    CHECK(rewound.at(1U).position.x == doctest::Approx(2.5F));

    EntityInterpolator interp(0.1, 0.05);
    f1[1U].velocity = {10.0F, 0.0F, 0.0F};
    interp.push_snapshot(1.0, f0);
    interp.push_snapshot(2.0, f1);
    const auto mid = interp.sample(1.6);
    REQUIRE(mid.contains(1U));
    CHECK(mid.at(1U).position.x == doctest::Approx(5.0F));
    const auto extrap = interp.sample(2.14);
    CHECK(extrap.at(1U).position.x == doctest::Approx(10.4F));

    ClientPredictor predictor(32U);
    NetEntityState init;
    init.entity_id = 1U;
    predictor.reset(init);
    auto step_fn = [](const NetEntityState& s, const PredictedInput& in) {
        NetEntityState next = s;
        next.position.x += in.move.x * in.dt;
        return next;
    };
    predictor.push_and_predict({1U, 0.1F, {10.0F, 0.0F, 0.0F}, 0U}, step_fn);
    predictor.push_and_predict({2U, 0.1F, {10.0F, 0.0F, 0.0F}, 0U}, step_fn);
    CHECK(predictor.current_state().position.x == doctest::Approx(2.0F));

    NetEntityState auth = init;
    auth.position.x = 1.5F;
    const ReconciliationResult rec = predictor.reconcile(1U, auth, step_fn);
    CHECK(rec.replayed_inputs == 1U);
    CHECK(rec.state.position.x == doctest::Approx(2.5F));
    CHECK(rec.correction_distance == doctest::Approx(0.5F));

    auto ep6 = parse_socket_endpoint("[2001:db8::1]:7777");
    REQUIRE(ep6.ok());
    CHECK(ep6.value().ipv6);
    CHECK(ep6.value().host == "2001:db8::1");
    CHECK(ep6.value().port == 7777U);
    CHECK(format_socket_endpoint(ep6.value()) == "[2001:db8::1]:7777");

    DtlsConfig dtls;
    dtls.enabled = true;
    CHECK_FALSE(dtls.validate().ok());
    dtls.cert_pem = "CERT";
    dtls.key_pem = "KEY";
    CHECK(dtls.validate().ok());

    ENetPeer enet;
    CHECK_FALSE(enet.immediate_flush());
    enet.set_immediate_flush(true);
    CHECK(enet.immediate_flush());
}

TEST_CASE("Binary netcode edge cases: empty string, varint limits, NaN floats, wrap-around, "
          "oversized budget, malformed IPv6, extreme interest radius") {
    BitWriter writer;
    writer.write_string("");
    writer.write_varuint(std::numeric_limits<std::uint64_t>::max());
    writer.write_varint(std::numeric_limits<std::int64_t>::min());
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float big = std::numeric_limits<float>::max();
    writer.write_quantized_float(nan, -10.0F, 10.0F, 12);
    writer.write_quantized_float(0.0F, -big, big, 12);
    const std::vector<std::uint8_t> bytes = writer.take_bytes();

    BitReader reader(bytes);
    const auto empty_str = reader.read_string();
    REQUIRE(empty_str.ok());
    CHECK(empty_str.value().empty());
    const auto max_u = reader.read_varuint();
    REQUIRE(max_u.ok());
    CHECK(max_u.value() == std::numeric_limits<std::uint64_t>::max());
    const auto min_i = reader.read_varint();
    REQUIRE(min_i.ok());
    CHECK(min_i.value() == std::numeric_limits<std::int64_t>::min());
    const auto q_nan = reader.read_quantized_float(-10.0F, 10.0F, 12);
    REQUIRE(q_nan.ok());
    CHECK(q_nan.value() == doctest::Approx(-10.0F));
    const auto q_big = reader.read_quantized_float(-big, big, 12);
    REQUIRE(q_big.ok());
    CHECK(std::isfinite(q_big.value()));

    BitWriter crafted;
    crafted.write_bits(SnapshotDeltaCodec::kMagic, 32);
    crafted.write_bits(SnapshotDeltaCodec::kVersion, 8);
    crafted.write_bool(false);
    crafted.write_varuint(static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max()) +
                          1ULL);
    crafted.write_varuint(0ULL);
    const auto crafted_res = SnapshotDeltaCodec::decode_delta(nullptr, crafted.take_bytes());
    CHECK_FALSE(crafted_res.ok());
    CHECK(crafted_res.error().message.find("uint32") != std::string::npos);

    AckSnapshotWindow wrap_win(8U);
    WorldSnapshot s_end;
    s_end.tick = std::numeric_limits<std::uint32_t>::max();
    WorldSnapshot s_zero;
    s_zero.tick = 0U;
    WorldSnapshot s_one;
    s_one.tick = 1U;
    wrap_win.record_sent(s_end);
    wrap_win.record_sent(s_zero);
    wrap_win.record_sent(s_one);
    REQUIRE(wrap_win.acknowledge(std::numeric_limits<std::uint32_t>::max()));
    REQUIRE(wrap_win.acknowledge(0U));
    CHECK_FALSE(wrap_win.acknowledge(std::numeric_limits<std::uint32_t>::max()));
    REQUIRE(wrap_win.acknowledge(1U));

    ClientPredictor pred(8U);
    NetEntityState st;
    st.entity_id = 1U;
    pred.reset(st);
    auto step_fn = [](const NetEntityState& s, const PredictedInput& in) {
        NetEntityState next = s;
        next.position.x += in.move.x * in.dt;
        return next;
    };
    pred.push_and_predict(
        {std::numeric_limits<std::uint32_t>::max(), 0.1F, {10.0F, 0.0F, 0.0F}, 0U}, step_fn);
    pred.push_and_predict({0U, 0.1F, {10.0F, 0.0F, 0.0F}, 0U}, step_fn);
    pred.push_and_predict({1U, 0.1F, {10.0F, 0.0F, 0.0F}, 0U}, step_fn);
    const ReconciliationResult rec = pred.reconcile(0U, st, step_fn);
    CHECK(rec.replayed_inputs == 1U);

    BandwidthBudgeter budgeter;
    budgeter.set_peer_budget(1, 32U);
    budgeter.mark_dirty(1, 7U, nan, 128U);
    const auto oversized = budgeter.select_for_tick(1);
    CHECK(oversized == std::vector<std::uint32_t>{7U});

    SpatialInterestGrid grid(nan);
    grid.upsert_entity(1U, {0.0F, 0.0F, 0.0F});
    grid.upsert_entity(2U, {nan, 0.0F, 0.0F});
    grid.set_peer_view(1, {0.0F, 0.0F, 0.0F}, 1.0e9F);
    CHECK(grid.relevant_entities(1) == std::vector<std::uint32_t>{1U});

    CHECK_FALSE(parse_socket_endpoint("[hello]:8080").ok());
    CHECK_FALSE(parse_socket_endpoint("[127.0.0.1]:8080").ok());
    CHECK_FALSE(parse_socket_endpoint("[fe80::1%]:7777").ok());
    CHECK_FALSE(parse_socket_endpoint("[fe80::1%a b]:7777").ok());
    CHECK_FALSE(parse_socket_endpoint("127.0.0.1:80:90").ok());
    CHECK_FALSE(parse_socket_endpoint(":::").ok());
    CHECK_FALSE(is_ipv6_address("127.0.0.1:8080"));
    CHECK(is_ipv6_address("fe80::1%en0"));
    const auto zoned = parse_socket_endpoint("[fe80::1%en0]:9000");
    REQUIRE(zoned.ok());
    CHECK(zoned.value().ipv6);
    CHECK(zoned.value().port == 9000U);
}

}
